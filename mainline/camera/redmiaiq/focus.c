// SPDX-License-Identifier: GPL-3.0-only
/* Contrast AF for GC08A3 and CN3927AF. A request selects statistics in
 * delivered-frame coordinates. Only IQ positions can reach the actuator.
 */
#include <math.h>
#include "aiq.h"

void aiq_focus_at(struct aiq *a, uint32_t request, uint16_t x, uint16_t y)
{
	a->af = (struct af_state){
		.request = request, .x = x, .y = y, .wait = 3,
		.fallback = a->af.locked || a->af.failed ? a->af.index : a->af.fallback,
	};
}

static double measure(const struct af_state *af, const struct redmi_isp_stats *st)
{
	double fine = 0, coarse = 0, total = 0;
	double x = af->x * (REDMI_AF_COLS / 65535.0);
	double y = af->y * (REDMI_AF_ROWS / 65535.0);

	/* Keep continuous AF on the central third. On a tap, use a tent
	 * kernel spanning three tiles in either direction. Clip at the
	 * edge without shifting the peak away from the selected subject.
	 */
	for (int i = 0; i < REDMI_AF_ROWS; i++) {
		for (int j = 0; j < REDMI_AF_COLS; j++) {
			double w;
			if (af->request)
				w = fmax(0, 1.5 - fabs(j + .5 - x)) * fmax(0, 1.5 - fabs(i + .5 - y));
			else
				w = i >= 4 && i < 8 && j >= 5 && j < 11;
			fine += st->af[i][j].fine * w;
			coarse += st->af[i][j].coarse * w;
			total += w;
		}
	}
	/* An untextured region has roughly equal power in both bands.
	 * Avoid rewarding sensor noise as the scene goes out of focus.
	 */
	if (coarse <= total * 288 || coarse < fine * 1.30)
		return 0;
	/* Both bands lose contrast on defocus. A quotient alone can prefer
	 * a blurred image where only the noise floor survives. Downweight
	 * noise, but keep the score monotonic in both edge energies. */
	return fine * coarse / ((fine + coarse) * total);
}

static void move(struct af_state *af, unsigned index)
{
	af->index = index;
	af->wait = 3;
}

static void track(struct aiq *a, double score)
{
	struct af_state *af = &a->af;
	double low = score, high = score, sum = 0;

	af->wait = 3;
	af->history[af->samples++ % ARRAY_LEN(af->history)] = score;
	if (af->samples < ARRAY_LEN(af->history))
		return;
	for (unsigned i = 0; i < ARRAY_LEN(af->history); i++) {
		low = fmin(low, af->history[i]);
		high = fmax(high, af->history[i]);
		sum += af->history[i];
	}
	/* Exclude single-frame spikes. Do not hunt in a blank or dark area. */
	double mean = (sum - high - low) / (ARRAY_LEN(af->history) - 2);
	if (mean > 0 && fabs(mean - af->reference) > fmax(af->tolerance, high - low))
		aiq_focus_at(a, af->request, af->x, af->y);
}

void aiq_autofocus(struct aiq *a, const struct redmi_isp_stats *st)
{
	struct af_state *af = &a->af;

	/* Never rank an older frame or report lock before the final I2C
	 * position has been applied and the lens has had time to settle.
	 */
	if (st->settings.focus != a->profile->focus[af->index])
		return;
	if (af->wait) {
		af->wait--;
		return;
	}
	double score = measure(af, st);
	if (af->returning) {
		af->returning = false;
		af->locked = af->reference > 0 && score >= af->reference * .70;
		af->failed = !af->locked;
		af->reference = score;
		af->wait = 15;
		return;
	}
	if (af->locked || af->failed) {
		track(a, score);
		return;
	}
	af->scores[af->index] = score;
	if (!af->count || score > af->scores[af->best])
		af->best = af->index;
	if (++af->count < 5) {
		move(af, af->index + 4);
		return;
	}
	/* Sweep every fourth position, then bracket the maximum at half
	 * steps. A tap also checks the two adjacent factory positions.
	 */
	if (af->count == 5 && af->scores[af->best] > 0)
		af->step = 2;
	while (!af->refinements && af->step) {
		if (af->best >= af->step)
			af->refine[af->refinements++] = af->best - af->step;
		if (af->best + af->step < AF_STEPS)
			af->refine[af->refinements++] = af->best + af->step;
		af->step = af->request ? af->step / 2 : 0;
	}
	if (af->refinements) {
		move(af, af->refine[--af->refinements]);
		return;
	}
	double peak = af->scores[af->best], low = peak;
	for (unsigned i = 0; i < AF_STEPS; i++)
		if (af->scores[i] > 0)
			low = fmin(low, af->scores[i]);
	af->reference = peak > low * 1.05 ? peak : 0;
	af->tolerance = fmax((peak - low) / 2, peak / 5);
	af->returning = true;
	move(af, af->reference ? af->best : af->fallback);
}
