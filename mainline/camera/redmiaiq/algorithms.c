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

static unsigned current_row(const struct iq_profile *iq, const struct redmi_isp_settings *s)
{
	double line_us = iq->slot ? 3800.0 / 288.0 : 3640.0 / 280.0;

	return nearest(iq, s->exposure * line_us * s->analogue * s->digital);
}

static void expose(struct aiq *a, const struct redmi_isp_stats *st)
{
	const struct iq_profile *iq = a->profile;
	const struct redmi_isp_settings *actual = &st->settings;
	struct redmi_isp_settings *p = &a->params.settings;

	a->level = fmax(1, st->green_sum / (2.0 * st->samples) - actual->black);
	if (!(st->flags & REDMI_AE_AUTO)) {
		a->index = a->goal = current_row(iq, actual);
		p->exposure = actual->exposure;
		p->analogue = actual->analogue;
		p->digital = actual->digital;
		return;
	}
	if ((st->frame & 3) == 1 || !st->frame) {
		const struct exposure *row = &iq->program[a->index];
		double energy = (double)row->us * row->analogue * 1024;

		/* Metering precedes DIP, so digital gain is absent in the RAW sum. */
		a->goal = nearest(iq, energy * iq->target / a->level);
	}
	if (a->index < a->goal)
		a->index++;
	else if (a->index > a->goal)
		a->index--;
	const struct exposure *e = &iq->program[a->index];
	p->exposure = e->lines;
	p->analogue = e->analogue;
	p->digital = e->digital;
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

static void focus_move(struct af_state *af, unsigned index)
{
	af->index = index;
	af->wait = 3;
}

static void autofocus(struct aiq *a, const struct redmi_isp_stats *st)
{
	struct af_state *af = &a->af;

	if (st->settings.focus != a->profile->focus[af->index])
		return;
	if (af->wait) {
		af->wait--;
		return;
	}
	if (!st->coarse)
		return;
	double score = (double)st->fine / st->coarse;
	if (af->locked) {
		af->wait = 3;
		af->history[af->samples++ % 6] = score;
		if (af->samples < 6)
			return;
		double max = 0, min = DBL_MAX;
		for (int i = 0; i < 6; i++) {
			max = fmax(max, af->history[i]);
			min = fmin(min, af->history[i]);
		}
		if (fabs(median(af->history, 6) - af->reference) < fmax(af->tolerance, max - min))
			return;
		*af = (struct af_state){ .wait = 3 };
		return;
	}
	af->scores[af->index] = score;
	if (!af->count || score > af->scores[af->best])
		af->best = af->index;
	af->count++;
	if (af->count < 5) {
		focus_move(af, af->index + 4);
		return;
	}
	if (af->count == 5) {
		if (af->best >= 2)
			af->refine[af->refinements++] = af->best - 2;
		if (af->best + 2 < AF_STEPS)
			af->refine[af->refinements++] = af->best + 2;
	}
	if (af->refinements) {
		focus_move(af, af->refine[--af->refinements]);
		return;
	}
	af->reference = af->scores[af->best];
	double min = af->reference;
	for (unsigned i = 0; i < AF_STEPS; i++)
		if (af->scores[i] > 0)
			min = fmin(min, af->scores[i]);
	af->tolerance = fmax((af->reference - min) / 2, af->reference / 8);
	af->locked = true;
	af->index = af->best;
	af->wait = 15;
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
	/* One exposure-program step is 0.1 EV. At the ends of the table
	 * compensate for residual under/overexposure using the RAW meter.
	 */
	unsigned row = current_row(iq, s);
	double brightness = a->level * s->digital / (1024.0 * iq->target);
	a->lv = iq->max_bv + 50 - (int)row + lround(10 * log2(brightness));
	unsigned i = fmin(floor(a->white), iq->lights - 2);
	double fraction = a->white - i;
	a->cct = lround(1.0 / ((1.0 - fraction) / iq->cct[i] + fraction / iq->cct[i + 1]));
	aiq_color(a);
	if (!iq->slot) {
		if (st->flags & REDMI_AF_AUTO) {
			autofocus(a, st);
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
