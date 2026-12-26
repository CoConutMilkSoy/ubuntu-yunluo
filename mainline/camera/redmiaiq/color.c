// SPDX-License-Identifier: GPL-3.0-only
/* Linear P2 colour correction and highlight recovery on ISP6s. */
#include <math.h>
#include <string.h>
#include "aiq.h"

struct projection {
	unsigned centre;
	float blend, weight;
};

static float distance(int r, int b, const struct gain *g)
{
	double x = (r - g->r) * .01, y = (b - g->b) * .01;

	return sqrt(x * x + y * y);
}

/* GainProjection finds a central light and projects R/B onto the line
 * through the extreme lamps. Keep the firmware's float rounding points.
 */
static struct projection project_color(const struct iq_profile *iq, int r, int b)
{
	const struct gain *g = iq->ccm_lights;
	const int last = CCM_COUNT - 1;
	int pos = 0, upper = 0;
	float nearest = 100;

	if (r < g[0].r || b > g[0].b)
		return (struct projection){ .centre = 0 };
	if (r >= g[last].r || b < g[last].b)
		return (struct projection){ .centre = last };
	if (r == g[0].r)
		return (struct projection){ .centre = 0 };
	for (int i = 0; i <= last; ++i) {
		float d = distance(r, b, g + i);

		if (r > g[i].r && upper < last)
			upper++;
		if (d < nearest) {
			nearest = fmaxf(d - .15, 0);
			pos = i;
		}
	}
	if (pos > upper + 1)
		pos--;
	else if (pos < upper - 1)
		pos++;
	if (!pos)
		pos = 1;
	if (pos == last)
		pos--;
	int dx = g[last].r - g[0].r, dy = g[last].b - g[0].b;
	float t = (float)((r - g[0].r) * dx + (b - g[0].b) * dy) / (dx * dx + dy * dy);
	int x = g[0].r + (int)(t * dx), y = g[0].b + (int)(t * dy);
	float dl = distance(x, y, g + pos - 1), dr = distance(x, y, g + pos + 1);
	struct gain foot = { x, 512, y };
	float dc = distance(r, b, g + pos), dp = distance(r, b, &foot);

	return (struct projection){ pos, dl / ((dl + dr) + .01), dc / ((dc + dp) + .01) };
}

static int blend(const int table[CCM_COUNT][9], struct projection p, unsigned i)
{
	unsigned j = p.centre;

	if (!j || j == CCM_COUNT - 1)
		return table[j][i];
	int outer = (1 - p.blend) * table[j - 1][i] + p.blend * table[j + 1][i];
	return p.weight * outer + (1 - p.weight) * table[j][i];
}

static void smooth_ccm(struct aiq *a)
{
	const struct iq_profile *iq = a->profile;
	const struct redmi_isp_settings *s = &a->params.settings;
	const int *w = iq->weights;
	int *out = a->params.ccm;
	struct projection p = project_color(iq, s->red, s->blue);
	unsigned hi = 0;

	while (hi < LV_COUNT - 1 && a->lv > iq->lv[hi])
		hi++;
	unsigned lo = hi && a->lv < iq->lv[hi] ? hi - 1 : hi;
	float t = hi == lo ? 0 : (float)(a->lv - iq->lv[lo]) / (iq->lv[hi] - iq->lv[lo] + 1);

	/* SmoothCCM mixes two LV records, then the previous two outputs.
	 * The history is independent for each stream and IQ revision.
	 */
	for (unsigned i = 0; i < 9; i++) {
		if (i % 4 == 0)
			continue;
		int value = t * blend(iq->matrices[hi], p, i) + (1 - t) * blend(iq->matrices[lo], p, i);
		out[i] = (value * w[0] + a->history[0][i] * w[1] + a->history[1][i] * w[2]) /
			 (w[0] + w[1] + w[2]);
	}
	for (unsigned i = 0; i < 3; i++) {
		int *row = out + 3 * i;
		int diagonal = 512 - row[(i + 1) % 3] - row[(i + 2) % 3];

		row[i] = diagonal < -4096 ? -4096 : diagonal > 4095 ? 4095 : diagonal;
	}
	memcpy(a->history[1], a->history[0], sizeof(a->history[1]));
	memcpy(a->history[0], out, sizeof(a->history[0]));
}

/* hlr_main selects the first entry on an exact interior breakpoint. */
static unsigned interval(int v, const int *axis, unsigned n)
{
	if (v >= axis[n - 1])
		return n - 1;
	for (unsigned i = 1; i < n; i++)
		if (v > axis[i - 1] && v < axis[i])
			return i;
	return 0;
}

static int linear(int v, const int *axis, unsigned hi, int y0, int y1)
{
	if (!hi || v >= axis[hi])
		return y1;
	int dx = axis[hi] - axis[hi - 1];
	int delta = (v - axis[hi - 1]) * (y1 - y0);
	return y0 + (delta + (delta < 0 ? -dx / 2 : dx / 2)) / dx;
}

static uint32_t highlights(const struct iq_profile *iq, int lv, int cct)
{
	unsigned x = interval(lv, iq->hlr_lv, 4);
	unsigned y = interval(cct, iq->hlr_cct, 3);
	unsigned x0 = x ? x - 1 : 0, y0 = y ? y - 1 : 0;
	const int (*grid)[4][3] = iq->hlr_grid;
	uint32_t result = 0;

	for (unsigned channel = 0; channel < 3; channel++) {
		int lo = linear(lv, iq->hlr_lv, x, grid[y0][x0][channel], grid[y0][x][channel]);
		int hi = linear(lv, iq->hlr_lv, x, grid[y][x0][channel], grid[y][x][channel]);

		result |= (uint32_t)linear(cct, iq->hlr_cct, y, lo, hi) << (8 * channel);
	}
	return result;
}

void aiq_color(struct aiq *a)
{
	if (a->profile->auto_ccm)
		smooth_ccm(a);
	a->params.settings.hlr = highlights(a->profile, a->lv, a->cct);
}
