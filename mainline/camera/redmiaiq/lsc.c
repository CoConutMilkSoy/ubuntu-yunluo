// SPDX-License-Identifier: GPL-3.0-only
/* L83 EEPROM Q13 gains -> IMGCI, verified against LscGaintoHWTbl. */
#include <math.h>
#include "aiq.h"

#define GRID REDMI_LSC_GRID
#define CELLS (GRID - 1)

static void knots(float *x, unsigned pixels)
{
	for (unsigned i = 0; i < CELLS; ++i)
		x[i] = i * (pixels / CELLS);
	x[CELLS] = pixels - 1;
}

/* Second derivatives for a natural cubic spline. Keep the single/double
 * precision boundaries of the ISP6s calibration code, including backsolve.
 */
static void spline(const float *x, const float *v, float *s, unsigned stride)
{
	float rhs[GRID] = {0};

	s[0] = s[CELLS * stride] = 0;
	for (unsigned i = 1; i < CELLS; ++i) {
		unsigned k = i * stride;
		float left = x[i] - x[i - 1], right = x[i + 1] - x[i];
		float width = x[i + 1] - x[i - 1];
		double w = left / width;
		double scale = 2.0 + w * s[k - stride];
		float before = (v[k] - v[k - stride]) / left;
		float after = (v[k + stride] - v[k]) / right;

		s[k] = (w - 1) / scale;
		rhs[i] = (6.0 * (after - before) / width - w * rhs[i - 1]) / scale;
	}
	for (int i = CELLS - 1; i > 0; --i) {
		unsigned k = i * stride;

		s[k] = s[k] * s[k + stride] + rhs[i];
	}
}

struct polynomial {
	double cubic, square, linear;
};

static struct polynomial edge(const float *s, unsigned stride, float delta, float length)
{
	float lo = s[0] * (length * length);
	float hi = s[stride] * (length * length);

	return (struct polynomial){ (hi - lo) / 6.0, lo / 2.0, delta - lo / 3.0 - hi / 6.0 };
}

static bool cell(uint16_t *out, const float *v, const float *sx, const float *sy,
		 float dx, float dy)
{
	struct polynomial top = edge(sx, 1, v[1] - v[0], dx);
	struct polynomial bottom = edge(sx + GRID, 1, v[GRID + 1] - v[GRID], dx);
	struct polynomial left = edge(sy, GRID, v[GRID] - v[0], dy);
	struct polynomial right = edge(sy + 1, GRID, v[GRID + 1] - v[1], dy);
	double cross = bottom.linear - top.linear - (right.cubic - left.cubic) -
		       (right.square - left.square);
	const float terms[11] = {
		bottom.cubic - top.cubic, right.cubic - left.cubic, top.cubic,
		bottom.square - top.square, right.square - left.square, left.cubic,
		top.square, cross, left.square, top.linear, left.linear,
	};

	/* Q11 sign-magnitude for the derivatives, unsigned Q12 for the DC term. */
	for (unsigned j = 0; j < ARRAY_LEN(terms); ++j) {
		long n = lroundf(terms[j] * 2048);

		if (n < -32767 || n > 32767)
			return false;
		out[j] = n < 0 ? 0x8000 | -n : n;
	}
	out[11] = lroundf(v[0] * 4096);
	return true;
}

bool lsc_convert(uint16_t *output, const uint16_t *grid, unsigned flip)
{
	float x[GRID], y[GRID], v[GRID * GRID], sx[GRID * GRID], sy[GRID * GRID];

	if (flip > 3)
		return false;
	knots(x, 816);
	knots(y, 612);
	for (unsigned phase = 0; phase < 4; ++phase) {
		for (unsigned j = 0; j < GRID; ++j) {
			for (unsigned i = 0; i < GRID; ++i) {
				unsigned row = (flip & 2) ? CELLS - j : j;
				unsigned col = (flip & 1) ? CELLS - i : i;
				unsigned src = 4 * (row * GRID + col) + (phase ^ flip);

				if (grid[src] < 4096 || grid[src] > 32768)
					return false;
				v[j * GRID + i] = grid[src] / 8192.0f;
			}
		}
		for (unsigned i = 0; i < GRID; ++i) {
			spline(x, v + i * GRID, sx + i * GRID, 1);
			spline(y, v + i, sy + i, GRID);
		}
		for (unsigned j = 0; j < CELLS; ++j) {
			for (unsigned i = 0; i < CELLS; ++i) {
				unsigned k = j * GRID + i;
				unsigned dest = ((j * CELLS + i) * 4 + phase) * 12;

				if (!cell(output + dest, v + k, sx + k, sy + k,
					  x[i + 1] - x[i], y[j + 1] - y[j]))
					return false;
			}
		}
	}
	return true;
}
