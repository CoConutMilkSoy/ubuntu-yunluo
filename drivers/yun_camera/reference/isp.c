// SPDX-License-Identifier: GPL-2.0
/* Freestanding AArch64: one Bayer quad per YUYV output pixel. */
#include <arm_neon.h>
typedef unsigned char u8;
enum { W = 800, H = 600, STRIDE = 1632 };
static u8 rgb[H+2][W+2][3];

static int clamp(int v, int lo, int hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static int channel(int a, int gain)
{
	return clamp((a * gain + 256) >> 9, 0, 255);
}

/* Smooth same-colour neighbours in the linear domain before lifting shadows. */
static u8 filtered[H][W][3];

static void denoise(int threshold)
{
	int y, i;
	uint8x16_t limit = vdupq_n_u8(threshold);
	for (y = 1; y <= H; ++y) {
		const u8 *p = &rgb[y][1][0];
		u8 *out = &filtered[y-1][0][0];
		int stride = sizeof(rgb[0]);
		for (i = 0; i < W*3; i += 16) {
			uint8x16_t mid = vld1q_u8(p+i);
			uint8x16_t lo = vqsubq_u8(mid, limit), hi = vqaddq_u8(mid, limit);
			uint16x8_t l = vshll_n_u8(vget_low_u8(mid), 2);
			uint16x8_t h = vshll_n_u8(vget_high_u8(mid), 2);
			int j;
			int offsets[] = {-3,3,-stride,stride};
			for (j = 0; j < 4; j++) {
				uint8x16_t v = vld1q_u8(p+i+offsets[j]);
				v = vmaxq_u8(lo, vminq_u8(hi,v));
				l = vaddw_u8(l, vget_low_u8(v));
				h = vaddw_u8(h, vget_high_u8(v));
			}
			vst1q_u8(out+i,vcombine_u8(vrshrn_n_u16(l,3),vrshrn_n_u16(h,3)));
		}
	}
}

static int correct(const u8 *p, const int *m)
{
	return clamp((p[0]*m[0] + p[1]*m[1] + p[2]*m[2] + 256) >> 9, 0, 255);
}

void convert(const u8 *src, u8 *dst, int front, int red, int blue,
	     const u8 *curve, int threshold, const int *matrix, int black)
{
	int y, x, c;
	for (y = 0; y < H+2; ++y) {
		const u8 *p = src + (10 + 2*y) * STRIDE + 14;
		for (x = 0; x < W+2; ++x, p += 2) {
			u8 *v = rgb[y][x];
			v[0] = channel(p[front]-black, red);
			v[1] = channel((p[1-front] + p[STRIDE+front] + 1)/2-black, 512);
			v[2] = channel(p[STRIDE+1-front]-black, blue);
		}
	}
	denoise(threshold);
	for (y = 0; y < H; ++y) {
		for (x = 0; x < W; x += 2) {
			int u = 0, v = 0;
			for (c = 0; c < 2; ++c) {
				int r = curve[correct(filtered[y][x+c], matrix+0)];
				int g = curve[correct(filtered[y][x+c], matrix+3)];
				int b = curve[correct(filtered[y][x+c], matrix+6)];
				dst[c*2] = 16 + ((66*r + 129*g + 25*b + 128) >> 8);
				u += -38*r - 74*g + 112*b;
				v += 112*r - 94*g - 18*b;
			}
			dst[1] = 128 + ((u + 256) >> 9);
			dst[3] = 128 + ((v + 256) >> 9);
			dst += 4;
		}
	}
}
