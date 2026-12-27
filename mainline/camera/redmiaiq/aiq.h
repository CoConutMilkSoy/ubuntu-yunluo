/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef REDMIAIQ_H
#define REDMIAIQ_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include <jansson.h>

#include "../redmi-isp.h"

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define MAX_AE 256
#define MAX_AE_CURVE 16
#define MAX_WB 32
#define AF_STEPS 17
#define ISO_COUNT 8
#define CCM_COUNT 5
#define LV_COUNT 6
#define IQ_LIMIT (128u * 1024)
#define IQ_ERR 256
#define IQ_DIGEST 65
#define IQ_CANONICAL (JSON_COMPACT | JSON_SORT_KEYS)
#define SENSOR_COUNT 2
#define IQ_SOCKET "/run/redmiaiq/control.sock"
#define IQ_FOLDER "/var/lib/redmiaiq/iqfiles"

struct exposure {
	uint32_t us, lines, analogue, digital;
	double energy;
};

struct gain {
	double r, g, b;
};

struct iq_field {
	const char *group, *name;
	unsigned offset, shift, width;
};

struct iq_curve {
	const struct iq_field *field;
	uint32_t values[ISO_COUNT];
};

struct iq_profile {
	json_t *doc;
	char digest[IQ_DIGEST];
	unsigned slot;
	unsigned target, count;
	int max_bv;
	double curve_exposure[MAX_AE_CURVE], curve_luma[MAX_AE_CURVE];
	unsigned curve_count;
	struct exposure program[MAX_AE];
	unsigned lights;
	struct gain wb[MAX_WB];
	int cct[MAX_WB];
	bool calibrate;
	unsigned focus[AF_STEPS];
	unsigned iso[ISO_COUNT];
	int black_delta[ISO_COUNT][4];
	struct iq_curve *curves;
	unsigned num_curves;
	bool dynamic_lut, auto_slopes;
	uint32_t lut[ISO_COUNT][256];
	bool auto_ccm;
	int lv[LV_COUNT], weights[3];
	int matrices[LV_COUNT][CCM_COUNT][9];
	struct gain ccm_lights[CCM_COUNT];
	int hlr_lv[4], hlr_cct[3], hlr_grid[3][4][3];
	struct redmi_isp_params base;
};

struct af_state {
	unsigned index, wait, count, best, refine[2], refinements, step;
	unsigned samples, fallback;
	uint32_t request;
	uint16_t x, y;
	double scores[AF_STEPS], history[6], reference, tolerance;
	bool returning, locked, failed;
};

struct aiq {
	const struct iq_profile *profile;
	struct redmi_isp_params params;
	struct gain factors;
	struct af_state af;
	double estimates[2][5];
	unsigned samples, index, goal;
	double white, white_goal, level, ae_target, ae_ev, ae_goal_ev;
	double wb_log[3], wb_damp, level_history[4];
	unsigned level_samples;
	bool ae_auto;
	int lv, cct;
	int history[2][9];
	unsigned iso;
};

extern const char *const sensor_names[SENSOR_COUNT];
int sensor_id(const char *name);
bool iq_digest(json_t *doc, char digest[IQ_DIGEST]);
struct iq_profile *iq_parse(json_t *doc, int slot, char error[IQ_ERR]);
struct iq_profile *iq_load(const char *file, int slot, char error[IQ_ERR]);
void iq_free(struct iq_profile *profile);
void iq_interpolate(const struct iq_profile *iq, unsigned iso, struct redmi_isp_params *params);
void aiq_color(struct aiq *aiq);
void aiq_focus_at(struct aiq *aiq, uint32_t request, uint16_t x, uint16_t y);
void aiq_autofocus(struct aiq *aiq, const struct redmi_isp_stats *stats);
void aiq_prepare(struct aiq *aiq, const struct iq_profile *iq, const struct redmi_isp_stats *stats);
const struct redmi_isp_params *aiq_process(struct aiq *aiq, const struct redmi_isp_stats *stats);
bool lsc_convert(uint16_t *output, const uint16_t *grid, unsigned flip);

struct plane {
	void *addr;
	size_t len;
};

struct meta_queue {
	int fd;
	enum v4l2_buf_type type;
	size_t size;
	unsigned count, free;
	struct plane maps[4];
	bool streaming;
};

int meta_open(struct meta_queue *q, enum v4l2_buf_type type);
void meta_close(struct meta_queue *q);
int meta_read(struct meta_queue *q, struct redmi_isp_stats *stats);
int meta_write(struct meta_queue *q, const struct redmi_isp_params *params);

#endif
