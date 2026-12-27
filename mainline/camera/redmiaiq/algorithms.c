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

static double target_luma(const struct iq_profile *iq,
			  const struct redmi_isp_settings *s)
{
	if (!iq->curve_count)
		return iq->target;
	/* RKAIQ ExpLevel is integration time in seconds times analogue and
	 * ISP digital gain. measured_energy uses line microseconds and Q6/Q10.
	 */
	double level = measured_energy(iq, s) / (64.0 * 1024.0 * 1e6);
	if (level <= iq->curve_exposure[0])
		return iq->curve_luma[0];
	for (unsigned i = 1; i < iq->curve_count; i++)
		if (level <= iq->curve_exposure[i]) {
			double x0 = iq->curve_exposure[i - 1], x1 = iq->curve_exposure[i];

			return iq->curve_luma[i - 1] +
			       (iq->curve_luma[i] - iq->curve_luma[i - 1]) *
			       (level - x0) / (x1 - x0);
		}
	return iq->curve_luma[iq->curve_count - 1];
}

/* RKAIQ imx678_IMX678-4LANE-INIT AecSpeed retention values. Large scene
 * changes also obey a per-frame log-exposure slew limit so one heavily damped
 * step cannot still produce a visible flash.
 */
#define AE_DAMP_OVER		0.30
#define AE_DAMP_UNDER		0.50
#define AE_MAX_STEP_EV		0.08

/* imx678 dampFactor: gains retain 0.70..0.90 of their previous value. */
#define WB_DAMP_MIN		0.70
#define WB_DAMP_MAX		0.90
#define WB_DAMP_STEP		0.05
#define WB_LEVEL_VARIANCE	0.04
#define WB_MAX_STEP_LOG2	0.025
#define WB_MAX_POSITION_STEP	0.04

static double interpolate_log(double low, double high, double t)
{
	return exp2(log2(low) + (log2(high) - log2(low)) * t);
}

static double raw_energy(const struct exposure *e)
{
	/* Metering happens before DIP, so digital gain is not in RAW. */
	return (double)e->us * e->analogue;
}

static double total_ev_for_raw(const struct iq_profile *iq, double raw_ev)
{
	unsigned low = 0;

	while (low + 2 < iq->count &&
	       raw_ev > log2(raw_energy(&iq->program[low + 1])))
		low++;
	const struct exposure *lo = &iq->program[low], *hi = &iq->program[low + 1];
	double lo_raw = log2(raw_energy(lo)), hi_raw = log2(raw_energy(hi));
	double lo_ev = log2(lo->energy), hi_ev = log2(hi->energy);
	double t = clamp((raw_ev - lo_raw) / (hi_raw - lo_raw), 0, 1);

	return lo_ev + (hi_ev - lo_ev) * t;
}

static double raw_ev_at_total(const struct iq_profile *iq, double ev)
{
	unsigned low = 0;

	while (low + 2 < iq->count && ev > log2(iq->program[low + 1].energy))
		low++;
	const struct exposure *lo = &iq->program[low], *hi = &iq->program[low + 1];
	double lo_ev = log2(lo->energy), hi_ev = log2(hi->energy);
	double t = clamp((ev - lo_ev) / (hi_ev - lo_ev), 0, 1);

	return log2(raw_energy(lo)) +
	       (log2(raw_energy(hi)) - log2(raw_energy(lo))) * t;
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
	a->ae_target = target_luma(iq, actual);
	if (!(st->flags & REDMI_AE_AUTO)) {
		a->ae_auto = false;
		a->ae_ev = a->ae_goal_ev = log2(measured_energy(iq, actual));
		a->index = a->goal = current_row(iq, actual);
		p->exposure = actual->exposure;
		p->analogue = actual->analogue;
		p->digital = actual->digital;
		return;
	}
	if (!a->ae_auto) {
		a->ae_auto = true;
		a->ae_ev = a->ae_goal_ev = log2(measured_energy(iq, actual));
		a->index = a->goal = current_row(iq, actual);
	}
	if ((st->frame & 3) == 1 || !st->frame) {
		double raw_ev = raw_ev_at_total(iq, a->ae_ev);

		/* Keep the target continuous instead of snapping to one of the five
		 * coarse interpolation anchors.
		 */
		a->ae_goal_ev = total_ev_for_raw(iq, raw_ev +
						 log2(a->ae_target / a->level));
		a->goal = nearest(iq, exp2(a->ae_goal_ev));
	}
	double gap = a->ae_goal_ev - a->ae_ev;

	if (fabs(gap) < 0.002) {
		a->ae_ev = a->ae_goal_ev;
	} else {
		double step = gap * (1.0 - (gap > 0 ? AE_DAMP_UNDER : AE_DAMP_OVER));

		a->ae_ev += clamp(step, -AE_MAX_STEP_EV, AE_MAX_STEP_EV);
	}
	a->index = nearest(iq, exp2(a->ae_ev));
	set_exposure(a, a->ae_ev);
}

static void update_wb_damp(struct aiq *a)
{
	double mean = 0, variance = 0;

	a->level_history[a->level_samples % ARRAY_LEN(a->level_history)] = a->level;
	if (a->level_samples < ARRAY_LEN(a->level_history))
		a->level_samples++;
	if (a->level_samples < ARRAY_LEN(a->level_history))
		return;
	for (unsigned i = 0; i < ARRAY_LEN(a->level_history); i++)
		mean += a->level_history[i];
	mean /= ARRAY_LEN(a->level_history);
	for (unsigned i = 0; i < ARRAY_LEN(a->level_history); i++) {
		double delta = a->level_history[i] - mean;

		variance += delta * delta;
	}
	variance /= ARRAY_LEN(a->level_history) * mean * mean;
	a->wb_damp += variance > WB_LEVEL_VARIANCE ? -WB_DAMP_STEP : WB_DAMP_STEP;
	a->wb_damp = clamp(a->wb_damp, WB_DAMP_MIN, WB_DAMP_MAX);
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
		a->wb_log[0] = log2(p->red);
		a->wb_log[1] = log2(p->green);
		a->wb_log[2] = log2(p->blue);
		a->samples = 0;
		a->level_samples = 0;
		a->wb_damp = WB_DAMP_MAX;
		return;
	}
	update_wb_damp(a);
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
	a->white += clamp((a->white_goal - a->white) * (1 - a->wb_damp),
			  -WB_MAX_POSITION_STEP, WB_MAX_POSITION_STEP);
	/* Compute the target at white_goal, then damp the final RGB gains
	 * directly in the log domain, matching RKAIQ's gain-level damping.
	 */
	unsigned gi = fmin(floor(a->white_goal), iq->lights - 2);
	double gt = clamp(a->white_goal - gi, 0, 1);
	const struct gain *glo = &iq->wb[gi], *ghi = &iq->wb[gi + 1];
	double goal[3] = {
		((1 - gt) * glo->r + gt * ghi->r) * f->r,
		((1 - gt) * glo->g + gt * ghi->g) * f->g,
		((1 - gt) * glo->b + gt * ghi->b) * f->b,
	};

	for (unsigned c = 0; c < ARRAY_LEN(a->wb_log); c++) {
		double target = log2(clamp(goal[c], 256, 2048));
		double delta = clamp((target - a->wb_log[c]) * (1 - a->wb_damp),
				     -WB_MAX_STEP_LOG2, WB_MAX_STEP_LOG2);

		a->wb_log[c] = clamp(a->wb_log[c] + delta, log2(256.0), log2(2048.0));
	}
	p->red = lround(clamp(exp2(a->wb_log[0]), 256, 2048));
	p->green = lround(clamp(exp2(a->wb_log[1]), 256, 2048));
	p->blue = lround(clamp(exp2(a->wb_log[2]), 256, 2048));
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
	a->ae_ev = a->ae_goal_ev = log2(measured_energy(iq, s));
	a->ae_target = target_luma(iq, s);
	a->ae_auto = true;
	a->white = a->white_goal = project(iq, (double)s->red / s->green, (double)s->blue / s->green);
	a->wb_log[0] = log2(s->red);
	a->wb_log[1] = log2(s->green);
	a->wb_log[2] = log2(s->blue);
	a->wb_damp = WB_DAMP_MAX;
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
	double brightness = a->level * s->digital / (1024.0 * a->ae_target);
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
