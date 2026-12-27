// SPDX-License-Identifier: GPL-3.0-only
/* 3A algorithms consume the completed frame's measurements. The sensor and
 * P2 parameter set are committed together for the following frame boundary.
 */
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "aiq.h"

static double clamp(double value, double lo, double hi)
{
	return fmin(hi, fmax(lo, value));
}

static double median(const double *values, unsigned n)
{
	double sorted[6];

	for (unsigned i = 0; i < n; i++) {
		unsigned j = i;
		while (j && sorted[j - 1] > values[i]) {
			sorted[j] = sorted[j - 1];
			--j;
		}
		sorted[j] = values[i];
	}
	return (sorted[n / 2] + sorted[(n - 1) / 2]) / 2;
}

static struct gain calibrated(const uint16_t v[4])
{
	unsigned r = v[0], g = (v[1] + v[2] + 1) / 2, b = v[3];
	unsigned peak = fmax(r, fmax(g, b)) * 512;

	if (!r || !g || !b)
		return (struct gain){1, 1, 1};
	return (struct gain){ (peak + r / 2) / r, (peak + g / 2) / g, (peak + b / 2) / b };
}

static double project(const struct iq_profile *iq, double r, double b)
{
	double best = DBL_MAX, position = 0;

	for (unsigned i = 1; i < iq->lights; i++) {
		const struct gain *a = &iq->wb[i - 1], *z = &iq->wb[i];
		double x = a->r / a->g, y = a->b / a->g;
		double dx = z->r / z->g - x, dy = z->b / z->g - y;
		double t = clamp(((r - x) * dx + (b - y) * dy) / (dx * dx + dy * dy), 0, 1);
		double error = hypot(x + dx * t - r, y + dy * t - b);

		if (error < best) {
			best = error;
			position = i - 1 + t;
		}
	}
	return position;
}

static unsigned nearest(const struct iq_profile *iq, double energy)
{
	double best = DBL_MAX;
	unsigned row = 0;

	for (unsigned i = 0; i < iq->count; i++) {
		double error = fabs(iq->program[i].energy - energy);

		if (error < best) {
			best = error;
			row = i;
		}
	}
	return row;
}

static double measured_energy(const struct iq_profile *iq, const struct redmi_isp_settings *s)
{
	double line_us = iq->slot ? 3800.0 / 288.0 : 3640.0 / 280.0;

	return s->exposure * line_us * s->analogue * s->digital;
}

static unsigned current_row(const struct iq_profile *iq, const struct redmi_isp_settings *s)
{
	return nearest(iq, measured_energy(iq, s));
}

/* LV is based on exposure energy, independent of how many program rows an
 * IQ file retains. Each factory row is 0.1 EV.
 */
static double program_position(const struct iq_profile *iq, double energy)
{
	double first = iq->program[0].energy;
	double last = iq->program[iq->count - 1].energy;

	return clamp(10 * log2(energy / first), 0, 10 * log2(last / first));
}

/* RKAIQ AecSpeed retention: dark->bright and over-exposure respond quickly,
 * bright->dark and under-exposure retain more of the last frame.
 */
#define AE_DAMP_OVER		0.15
#define AE_DAMP_UNDER		0.45

static double interpolate_log(double low, double high, double t)
{
	return exp2(log2(low) + (log2(high) - log2(low)) * t);
}

static void set_exposure(struct aiq *a, double ev)
{
	const struct iq_profile *iq = a->profile;
	struct redmi_isp_settings *p = &a->params.settings;
	unsigned low = 0;
	double t, lines, analogue, digital;

	while (low + 2 < iq->count && ev > log2(iq->program[low + 1].energy))
		low++;
	const struct exposure *lo = &iq->program[low], *hi = &iq->program[low + 1];
	double lo_ev = log2(lo->energy), hi_ev = log2(hi->energy);

	t = clamp((ev - lo_ev) / (hi_ev - lo_ev), 0, 1);
	lines = interpolate_log(lo->lines, hi->lines, t);
	analogue = interpolate_log(lo->analogue, hi->analogue, t);
	digital = interpolate_log(lo->digital, hi->digital, t);
	p->exposure = lround(clamp(lines, iq->slot ? 6.0 : 2.0, iq->slot ? 2520.0 : 2532.0));
	if (iq->slot) {
		long gain = lround(analogue);

		gain = ((gain + 2) / 4) * 4;
		analogue = clamp((double)gain, 64.0, 1024.0);
	} else {
		analogue = lround(clamp(analogue, 64.0, 1024.0));
	}
	p->analogue = analogue;
	p->digital = lround(clamp(digital, 1024.0, 2560.0));
}

static void expose(struct aiq *a, const struct redmi_isp_stats *st)
{
	const struct iq_profile *iq = a->profile;
	const struct redmi_isp_settings *actual = &st->settings;
	struct redmi_isp_settings *p = &a->params.settings;

	a->level = fmax(1, st->green_sum / (2.0 * st->samples) - actual->black);
	if (!(st->flags & REDMI_AE_AUTO)) {
		a->ae_auto = false;
		a->ae_ev = log2(measured_energy(iq, actual));
		a->index = a->goal = current_row(iq, actual);
		p->exposure = actual->exposure;
		p->analogue = actual->analogue;
		p->digital = actual->digital;
		return;
	}
	if (!a->ae_auto) {
		a->ae_auto = true;
		a->ae_ev = log2(measured_energy(iq, actual));
		a->index = a->goal = current_row(iq, actual);
	}
	if ((st->frame & 3) == 1 || !st->frame) {
		const struct exposure *row = &iq->program[a->index];
		double energy = (double)row->us * row->analogue * 1024;

		/* Metering precedes DIP, so digital gain is absent in the RAW sum. */
		a->goal = nearest(iq, energy * iq->target / a->level);
	}
	double target = log2(iq->program[a->goal].energy);
	double gap = target - a->ae_ev;

	if (fabs(gap) < 0.002)
		a->ae_ev = target;
	else
		a->ae_ev += gap * (1.0 - (gap > 0 ? AE_DAMP_UNDER : AE_DAMP_OVER));
	a->index = nearest(iq, exp2(a->ae_ev));
	set_exposure(a, a->ae_ev);
}

static void balance(struct aiq *a, const struct redmi_isp_stats *st)
{
	struct redmi_isp_settings *p = &a->params.settings;
	const struct iq_profile *iq = a->profile;
	const struct redmi_isp_settings *s = &st->settings;
	const struct gain *f = &a->factors;

	if (!(st->flags & REDMI_AWB_AUTO)) {
		a->white = a->white_goal = project(iq, (double)s->red / s->green,
						   (double)s->blue / s->green);
		p->red = s->red;
		p->green = s->green;
		p->blue = s->blue;
		a->samples = 0;
		return;
	}
	if ((st->frame & 3) == 1 && st->valid >= 8) {
		double floor = (double)s->black * st->valid;
		double r = st->red_sum - floor, b = st->blue_sum - floor;
		double g = st->green_valid_sum / 2.0 - floor;

		if (r > 0 && b > 0 && g > 0) {
			unsigned k = a->samples % 5;
			a->estimates[0][k] = g / r * f->g / f->r;
			a->estimates[1][k] = g / b * f->g / f->b;
			a->samples++;
			unsigned n = a->samples < 5 ? a->samples : 5;
			a->white_goal = project(iq, median(a->estimates[0], n),
						    median(a->estimates[1], n));
		}
	}
	a->white += clamp((a->white_goal - a->white) / 6, -.125, .125);
	unsigned i = fmin(floor(a->white), iq->lights - 2);
	double t = a->white - i;
	const struct gain *lo = &iq->wb[i], *hi = &iq->wb[i + 1];

	p->red = lround(clamp(((1 - t) * lo->r + t * hi->r) * f->r, 256, 2048));
	p->green = lround(clamp(((1 - t) * lo->g + t * hi->g) * f->g, 256, 2048));
	p->blue = lround(clamp(((1 - t) * lo->b + t * hi->b) * f->b, 256, 2048));
}

void aiq_prepare(struct aiq *a, const struct iq_profile *iq, const struct redmi_isp_stats *st)
{
	const struct redmi_isp_calibration *cal = &st->calibration;
	const struct redmi_isp_settings *s = &st->settings;

	memset(a, 0, sizeof(*a));
	a->profile = iq;
	a->params = iq->base;
	a->params.settings.stream = s->stream;
	a->factors = (struct gain){1, 1, 1};
	if (iq->calibrate && (cal->valid & REDMI_CAL_AWB)) {
		struct gain unit = calibrated(cal->unit), golden = calibrated(cal->golden);
		a->factors = (struct gain){unit.r / golden.r, unit.g / golden.g, unit.b / golden.b};
	}
	if (a->params.settings.lsc && (!(cal->valid & REDMI_CAL_LSC) ||
	    !lsc_convert(a->params.shading, cal->gain, iq->slot ? 3 : 1)))
		a->params.settings.lsc = 0;
	a->index = a->goal = current_row(iq, s);
	a->ae_ev = log2(measured_energy(iq, s));
	a->ae_auto = true;
	a->white = a->white_goal = project(iq, (double)s->red / s->green, (double)s->blue / s->green);
	a->af.wait = 10;
}

const struct redmi_isp_params *aiq_process(struct aiq *a, const struct redmi_isp_stats *st)
{
	const struct iq_profile *iq = a->profile;
	struct redmi_isp_settings *p = &a->params.settings;
	const struct redmi_isp_settings *s = &st->settings;

	if (!iq || !st->samples || !s->green || s->stream != p->stream || s->slot != iq->slot)
		return NULL;
	p->sequence = st->frame;
	expose(a, st);
	balance(a, st);
	/* At the ends of the exposure table compensate for residual
	 * under/overexposure using the RAW meter.
	 */
	double row = program_position(iq, measured_energy(iq, s));
	double brightness = a->level * s->digital / (1024.0 * iq->target);
	a->lv = iq->max_bv + 50 - lround(row) + lround(10 * log2(brightness));
	unsigned i = fmin(floor(a->white), iq->lights - 2);
	double fraction = a->white - i;
	a->cct = lround(1.0 / ((1.0 - fraction) / iq->cct[i] + fraction / iq->cct[i + 1]));
	aiq_color(a);
	if (!iq->slot) {
		if (st->flags & REDMI_AF_AUTO) {
			aiq_autofocus(a, st);
			p->focus = iq->focus[a->af.index];
		} else {
			p->focus = s->focus;
			a->af = (struct af_state){ .wait = 10 };
		}
	}
	/* Both factory sensor drivers report ISO 100 at unity gain. */
	a->iso = (100U * ((s->analogue * s->digital) >> 6) + 512U) / 1024U;
	iq_interpolate(iq, a->iso, &a->params);
	return &a->params;
}
