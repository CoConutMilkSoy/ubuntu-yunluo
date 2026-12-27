/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef REDMI_AF_H
#define REDMI_AF_H

#include "redmi-isp.h"

#define REDMI_AF_TILE 102

static inline int redmi_green(const __u8 *p, unsigned int stride)
{
	/* Sum the two green sites of a rear-camera GRBG quad. */
	return p[0] + p[stride + 1];
}

static inline void redmi_af_meter(const __u8 *raw, struct redmi_isp_stats *stats)
{
	const unsigned int stride = REDMI_AF_TILE * REDMI_AF_COLS;
	unsigned int i, j, x, y;

	/* Sample 12 x 12 quads per tile. Maximum energy in either band
	 * is 2 * 144 * 510^2. Both neighbours stay within the same tile.
	 */
	for (i = 0; i < REDMI_AF_ROWS; i++) {
		for (j = 0; j < REDMI_AF_COLS; j++) {
			const __u8 *tile = raw + (i * stride + j) * REDMI_AF_TILE;
			unsigned int fine = 0, coarse = 0;

			for (y = 0; y + 11 < REDMI_AF_TILE; y += 8) {
				for (x = 0; x + 11 < REDMI_AF_TILE; x += 8) {
					const __u8 *p = tile + y * stride + x;
					int g = redmi_green(p, stride);
					int dx = g - redmi_green(p + 2, stride);
					int dy = g - redmi_green(p + 2 * stride, stride);

					fine += dx * dx + dy * dy;
					dx = g - redmi_green(p + 10, stride);
					dy = g - redmi_green(p + 10 * stride, stride);
					coarse += dx * dx + dy * dy;
				}
			}
			stats->af[i][j].fine = fine;
			stats->af[i][j].coarse = coarse;
		}
	}
}

#endif
