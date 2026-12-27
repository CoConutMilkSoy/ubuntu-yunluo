/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
#ifndef REDMI_ISP_H
#define REDMI_ISP_H

#include <linux/types.h>
#include <linux/videodev2.h>

/* Little endian, fixed size. Statistics and settings belong to one stream.
 * Sequence is the originating frame number, not the desired DMA address or
 * a request to run a command queue. The driver owns all routing and tiling.
 */
#define V4L2_META_FMT_REDMI_STATS  v4l2_fourcc('R', 'M', 'S', '3')
#define V4L2_META_FMT_REDMI_PARAMS v4l2_fourcc('R', 'M', 'P', '2')
#define REDMI_ISP_ABI 2
#define REDMI_AE_AUTO  (1U << 0)
#define REDMI_AWB_AUTO (1U << 1)
#define REDMI_AF_AUTO  (1U << 2)
#define REDMI_APPLIED  (1U << 3)
#define REDMI_CAL_AWB  (1U << 0)
#define REDMI_CAL_LSC  (1U << 1)
#define REDMI_LSC_GRID 15
#define REDMI_LSC_WORDS (14 * 14 * 4 * 12)
#define REDMI_AF_COLS 16
#define REDMI_AF_ROWS 12

struct redmi_isp_settings {
	__u32 version;
	__u32 stream;
	__u32 slot;	/* 0 GC08A3, 1 HI846 */
	__u32 sequence;
	__u32 profile;	/* IQ file revision, echoed in the statistics */
	__u32 exposure;	/* lines */
	__u32 analogue;	/* Q6 */
	__u32 digital;	/* Q10 */
	__u32 focus;	/* CN3927AF code or zero for fixed focus */
	__u32 black;	/* RAW8 units */
	__u32 red;	/* Q9 */
	__u32 green;
	__u32 blue;
	__u32 lsc;	/* 0 bypasses IMGCI, 1..32 is the Q5 shading ratio */
	__u32 hlr;	/* highlight protection weights and strength, 5/5/3 bits */
	__s32 black_delta[4]; /* per-channel black-level correction, RAW8 Q4 */
};

struct redmi_isp_params {
	struct redmi_isp_settings settings;
	__s32 ccm[9];	/* signed Q9 */
	__u32 gamma[192]; /* unsigned 10-bit */
	/* ISP6s coefficient words in NVRAM order, filtered by fixed masks. */
	__u32 obc[15];
	__u32 dm[24];
	__u32 ynr[52];
	__u32 bpc[18];
	__u32 cnr[29];
	__u32 abf[10];
	__u32 ccr[12];
	__u32 ee[34];
	__u32 ynr_lut[256];
	__u16 shading[REDMI_LSC_WORDS];
};

struct redmi_isp_calibration {
	__u32 valid;
	__u16 unit[4], golden[4]; /* R, Gr, Gb, B */
	__u16 gain[REDMI_LSC_GRID * REDMI_LSC_GRID * 4]; /* Q13, native phase */
};

/* One entry per 102 x 102 pixels of the delivered image. Energy of green
 * differences along both axes at 2 and 10 pixels. Zero on fixed-focus paths.
 */
struct redmi_af_window {
	__u32 fine;
	__u32 coarse;
};

struct redmi_isp_stats {
	struct redmi_isp_settings settings;
	__u32 frame;
	__u32 flags;
	__u32 samples;
	__u32 green_sum; /* both greens, including clipped sites */
	__u32 valid;
	__u32 red_sum;
	__u32 green_valid_sum; /* both greens */
	__u32 blue_sum;
	__u32 histogram[16];
	struct redmi_af_window af[REDMI_AF_ROWS][REDMI_AF_COLS];
	struct redmi_isp_calibration calibration;
};

#endif
