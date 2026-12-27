// SPDX-License-Identifier: GPL-3.0-only
/* Exercise the same ARM64 algorithms linked into the tablet daemon. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../camera/redmiaiq/aiq.h"
#include "../camera/redmi-af.h"

static void measure_test(void)
{
	enum { W = REDMI_AF_TILE * REDMI_AF_COLS, H = REDMI_AF_TILE * REDMI_AF_ROWS };
	struct redmi_isp_stats st = {};
	uint8_t *raw = calloc(W, H);

	assert(raw);
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++)
			raw[y * W + x] = x % REDMI_AF_TILE + y % REDMI_AF_TILE;
	redmi_af_meter(raw, &st);
	for (int i = 0; i < REDMI_AF_ROWS; i++)
		for (int j = 0; j < REDMI_AF_COLS; j++) {
			assert(st.af[i][j].fine == 2 * 144 * 4 * 4);
			assert(st.af[i][j].coarse == 2 * 144 * 20 * 20);
		}
	memset(raw, 0, W * H);
	raw[(H - 14) * W + W - REDMI_AF_TILE + 2] = 255;
	redmi_af_meter(raw, &st);
	assert(st.af[11][15].fine == 255 * 255 && !st.af[11][15].coarse);
	assert(!st.af[0][0].fine && !st.af[11][14].fine);
	free(raw);
}

static void focus_test(struct aiq *a, struct redmi_isp_stats *st)
{
	const unsigned *codes = a->profile->focus;
	int points[][3] = {{0, 0, 0}, {65535, 0, 7}, {0, 65535, 11}, {65535, 65535, 16},
			   {32768, 32768, 9}, {3540, 49999, 3}};

	for (unsigned k = 0; k < ARRAY_LEN(points); k++) {
		int x = points[k][0], y = points[k][1], goal = points[k][2];
		aiq_focus_at(a, k + 1, x, y);
		assert(!a->af.locked);
		for (unsigned n = 0; n < 55; n++) {
			int col = x * REDMI_AF_COLS / 65536, row = y * REDMI_AF_ROWS / 65536;
			for (int i = 0; i < REDMI_AF_ROWS; i++)
				for (int j = 0; j < REDMI_AF_COLS; j++) {
					int target = abs(i - row) <= 1 && abs(j - col) <= 1 ? goal : 14;
					int delta = abs((int)st->settings.focus - (int)codes[target]);
					st->af[i][j] = (struct redmi_af_window){ 20000 - 60 * delta, 50000 };
				}
			st->frame++;
			const struct redmi_isp_params *p = aiq_process(a, st);
			assert(!a->af.locked || st->settings.focus == codes[goal]);
			st->settings = p->settings;
		}
		assert(a->af.locked && a->af.request == k + 1 && st->settings.focus == codes[goal]);
	}
	unsigned previous = st->settings.focus;
	aiq_focus_at(a, 98, 1, 0);
	aiq_focus_at(a, 99, 1, 0);
	memset(st->af, 0, sizeof(st->af));
	for (unsigned n = 0; n < 55; n++) {
		st->frame++;
		st->settings = aiq_process(a, st)->settings;
	}
	assert(a->af.request == 99 && !a->af.locked && a->af.failed);
	assert(st->settings.focus == previous);
	st->flags &= ~REDMI_AF_AUTO;
	st->settings.focus = 251;
	assert(aiq_process(a, st)->settings.focus == 251 && !a->af.request);
	st->flags |= REDMI_AF_AUTO;
}

static double exposure_log2(const struct iq_profile *iq,
			    const struct redmi_isp_settings *s)
{
	double line_us = iq->slot ? 3800.0 / 288.0 : 3640.0 / 280.0;

	return log2(s->exposure * line_us * s->analogue * s->digital);
}

static double curve_luma(const struct iq_profile *iq,
			 const struct redmi_isp_settings *s)
{
	double line_us = iq->slot ? 3800.0 / 288.0 : 3640.0 / 280.0;
	double level = s->exposure * line_us * 1e-6 * (s->analogue / 64.0) * (s->digital / 1024.0);

	if (level <= iq->curve_exposure[0])
		return iq->curve_luma[0];
	for (unsigned i = 1; i < iq->curve_count; i++)
		if (level <= iq->curve_exposure[i])
			return iq->curve_luma[i - 1] +
			       (iq->curve_luma[i] - iq->curve_luma[i - 1]) *
			       (level - iq->curve_exposure[i - 1]) /
			       (iq->curve_exposure[i] - iq->curve_exposure[i - 1]);
	return iq->curve_luma[iq->curve_count - 1];
}

static void target_curve_test(struct iq_profile *iq)
{
	struct aiq a = {};
	struct redmi_isp_stats st = {
		.settings = {
			.version = REDMI_ISP_ABI, .stream = 6, .slot = iq->slot,
			.analogue = 64, .digital = 1024, .black = 16,
			.red = iq->wb[1].r, .green = iq->wb[1].g, .blue = iq->wb[1].b,
			.focus = iq->slot ? 0 : iq->focus[8],
		},
		.samples = 100, .valid = 100, .green_sum = 3000, .green_valid_sum = 23200,
	};

	static const double rear_target[] = { 50, 48, 45, 37, 30, 20 };
	static const double front_target[] = { 48, 50, 52, 45, 32, 25 };
	static const double expected_exposure[] = { 0, .01, .02, .03, .049, .06125 };
	const double *expected_target = iq->slot ? front_target : rear_target;

	assert(iq->curve_count == 6);
	for (unsigned i = 0; i < iq->curve_count; i++) {
		assert(fabs(iq->curve_exposure[i] - expected_exposure[i]) < 1e-9);
		assert(iq->curve_luma[i] == expected_target[i]);
	}
	for (unsigned i = 0; i < iq->curve_count; i++) {
		st.settings.exposure = i == iq->curve_count - 1 ? (iq->slot ? 2520 : 2532)
							       : iq->program[i].lines;
		st.settings.analogue = i == iq->curve_count - 1 ? 1024 : iq->program[i].analogue;
		st.settings.digital = i == iq->curve_count - 1 ? (iq->slot ? 1920 : 2560)
							      : iq->program[i].digital;
		aiq_prepare(&a, iq, &st);
		assert(aiq_process(&a, &st));
		assert(fabs(a.ae_target - curve_luma(iq, &st.settings)) < 1e-9);
	}
	st.settings.exposure = iq->slot ? 2520 : 2532;
	st.settings.analogue = 1024;
	st.settings.digital = iq->slot ? 1920 : 2560;
	aiq_prepare(&a, iq, &st);
	assert(aiq_process(&a, &st));
	assert(fabs(a.ae_target - iq->curve_luma[5]) < 1e-9);

	json_auto_t *legacy = json_deep_copy(iq->doc);
	assert(json_object_del(json_object_get(legacy, "ae"), "curve") == 0);
	char error[IQ_ERR];
	struct iq_profile *plain = iq_parse(legacy, iq->slot, error);
	assert(plain && !plain->curve_count && plain->target == iq->target);
	iq_free(plain);
}

static void smoothing_test(struct iq_profile *dialed)
{
	struct iq_profile fixed = *dialed;
	struct iq_profile *iq = &fixed;
	struct aiq a = {};
	struct redmi_isp_stats st = {
		.settings = {
			.version = REDMI_ISP_ABI, .stream = 7, .slot = iq->slot,
			.exposure = iq->program[2].lines, .analogue = iq->program[2].analogue,
			.digital = iq->program[2].digital, .black = 16,
			.red = iq->wb[1].r, .green = iq->wb[1].g, .blue = iq->wb[1].b,
			.focus = iq->slot ? 0 : iq->focus[8],
		},
		.samples = 100, .valid = 100, .green_sum = 5200, .green_valid_sum = 23200,
	};

	fixed.curve_count = 0;
	aiq_prepare(&a, iq, &st);
	st.flags = REDMI_AE_AUTO;
	double previous = exposure_log2(iq, &st.settings);
	double initial = previous;
	for (st.frame = 0; st.frame < 90; st.frame++) {
		const struct redmi_isp_params *p = aiq_process(&a, &st);

		assert(p);
		double current = exposure_log2(iq, &p->settings);

		assert(fabs(previous - current) <= 0.13);
		previous = current;
		st.settings = p->settings;
	}
	assert(previous - initial > 1.5);
	double peak = previous;
	st.green_sum = 27200;
	for (; st.frame < 180; st.frame++) {
		const struct redmi_isp_params *p = aiq_process(&a, &st);

		assert(p);
		double current = exposure_log2(iq, &p->settings);

		assert(fabs(previous - current) <= 0.13);
		previous = current;
		st.settings = p->settings;
	}
	assert(peak - previous > 0.5);

	memset(&a, 0, sizeof(a));
	st = (struct redmi_isp_stats){
		.settings = {
			.version = REDMI_ISP_ABI, .stream = 8, .slot = iq->slot,
			.exposure = iq->program[1].lines, .analogue = iq->program[1].analogue,
			.digital = iq->program[1].digital, .black = 16,
			.red = iq->wb[1].r, .green = iq->wb[1].g, .blue = iq->wb[1].b,
			.focus = iq->slot ? 0 : iq->focus[8],
		},
		.samples = 100, .valid = 100, .green_sum = 3000, .green_valid_sum = 23200,
	};
	double floor = st.settings.black * st.valid;
	double signal = 10000;
	double initial_red = st.settings.red, initial_blue = st.settings.blue;

	st.red_sum = lround(floor + signal * st.settings.green / initial_red);
	st.blue_sum = lround(floor + signal * st.settings.green / initial_blue);
	aiq_prepare(&a, iq, &st);
	st.flags = REDMI_AWB_AUTO;
	for (st.frame = 0; st.frame < 20; st.frame++) {
		const struct redmi_isp_params *p = aiq_process(&a, &st);

		assert(p);
		st.settings = p->settings;
	}
	st.red_sum = lround(floor + signal * iq->wb[4].g / iq->wb[4].r);
	st.blue_sum = lround(floor + signal * iq->wb[4].g / iq->wb[4].b);
	double red = st.settings.red, blue = st.settings.blue;
	for (; st.frame < 180; st.frame++) {
		const struct redmi_isp_params *p = aiq_process(&a, &st);

		assert(p);
		assert(fabs(log2((double)p->settings.red / red)) <= 0.04);
		assert(fabs(log2((double)p->settings.green / st.settings.green)) <= 0.04);
		assert(fabs(log2((double)p->settings.blue / blue)) <= 0.04);
		red = p->settings.red;
		blue = p->settings.blue;
		st.settings = p->settings;
	}
	assert(log2(red / initial_red) > 0.25 && log2(blue / initial_blue) < -0.25);
	assert(fabs(log2((double)red / iq->wb[4].r)) < 0.05);
	assert(fabs(log2((double)blue / iq->wb[4].b)) < 0.05);
}

static void invalid(struct iq_profile *iq, const char *section, const char *key, json_t *value)
{
	json_auto_t *doc = json_deep_copy(iq->doc);
	json_t *parent = section ? json_object_get(doc, section) : doc;
	char error[IQ_ERR] = {};

	assert(json_object_set_new(parent, key, value) == 0);
	assert(!iq_parse(doc, iq->slot, error) && error[0]);
}

static void selftest(struct iq_profile *iq)
{
	struct aiq a;
	struct redmi_isp_stats st = {
		.settings = {
			.version = REDMI_ISP_ABI, .stream = 1, .slot = iq->slot,
			.analogue = 64, .digital = 1024, .exposure = 740, .black = 16,
			.red = 780, .green = 512, .blue = 880, .focus = iq->slot ? 0 : 214,
		},
		.samples = 100, .valid = 100, .green_sum = 3000, .green_valid_sum = 3000,
		.red_sum = 2200, .blue_sum = 2100,
	};

	invalid(iq, NULL, "sensor", json_string(sensor_names[!iq->slot]));
	invalid(iq, NULL, "version", json_true());
	invalid(iq, NULL, "black", json_integer(64));
	invalid(iq, NULL, "registers", json_array());
	invalid(iq, "ae", "program", json_pack("[[iii],[iii]]", 5000, 1024, 1024, 1000, 1024, 1024));
	invalid(iq, "ae", "curve", json_pack("{s:[i],s:[i]}",
					      "exp_level_us", 0, "setpoint_q8", 10240));
	invalid(iq, "ae", "curve", json_pack("{s:[i,i],s:[i,i]}",
					      "exp_level_us", 10000, 10000, "setpoint_q8", 10240, 10240));
	invalid(iq, "ae", "curve", json_pack("{s:[i,i],s:[i,i]}",
					      "exp_level_us", 0, 100000, "setpoint_q8", 10240, 65281));
	invalid(iq, "awb", "cct", json_pack("[ii]", 3100, 3100));
	invalid(iq, "ccm", "weights", json_pack("[iii]", 0, 0, 0));
	invalid(iq, "hlr", "grid", json_array());
	invalid(iq, "ynr", "YNR_SL2_SP0", json_integer(64));
	invalid(iq, "dm", "DM_BYP", json_integer(1));
	invalid(iq, "af", "positions", json_pack("[i]", 1000));
	invalid(iq, NULL, "gamma", json_array());
	invalid(iq, NULL, "iso", json_pack("[iiiiiiii]", 100, 200, 400, 800, 800, 900, 1000, 1100));
	json_auto_t *lut = json_deep_copy(json_object_get(iq->doc, "ynr_lut"));
	assert(!json_array_set_new(json_array_get(lut, 0), 127, json_integer(0x8000)));
	invalid(iq, NULL, "ynr_lut", json_incref(lut));

	aiq_prepare(&a, iq, &st);
	assert(iq->count == 5);
	target_curve_test(iq);
	assert(!a.params.settings.lsc);
	st.calibration.valid = REDMI_CAL_LSC;
	for (unsigned i = 0; i < ARRAY_LEN(st.calibration.gain); i++)
		st.calibration.gain[i] = 8192;
	aiq_prepare(&a, iq, &st);
	assert(a.params.settings.lsc == 32);
	for (unsigned i = 0; i < REDMI_LSC_WORDS; i++)
		assert(a.params.shading[i] == (i % 12 == 11 ? 4096 : 0));
	st.calibration.gain[7] = 0;
	aiq_prepare(&a, iq, &st);
	assert(!a.params.settings.lsc);

	const struct redmi_isp_params *p = aiq_process(&a, &st);
	assert(p && p->settings.exposure == 740 && p->settings.blue == 880 &&
	       p->settings.red == 780 && a.iso == 100);
	st.settings.stream++;
	assert(!aiq_process(&a, &st));
	st.settings.stream--;
	st.flags = REDMI_AE_AUTO | REDMI_AWB_AUTO | REDMI_AF_AUTO;
	unsigned start = a.index;
	bool smooth = false;
	for (st.frame = 1; st.frame <= 180; st.frame++) {
		unsigned before = a.index;
		p = aiq_process(&a, &st);
		assert(p && p->settings.sequence == st.frame && p->settings.slot == iq->slot);
		assert(abs((int)a.index - (int)before) <= 1);
		assert(p->settings.red >= 256 && p->settings.blue <= 2048);
		assert(!(p->settings.hlr & ~0x71f1f));
		bool anchor = false;
		for (unsigned i = 0; i < iq->count; i++) {
			const struct exposure *e = &iq->program[i];
			if (p->settings.exposure == e->lines && p->settings.analogue == e->analogue &&
			    p->settings.digital == e->digital)
				anchor = true;
		}
		smooth |= !anchor;
		st.settings = p->settings;
		if (!iq->slot) {
			st.af[5][7].fine = 10000 - 20 * abs((int)st.settings.focus - (int)iq->focus[8]);
			st.af[5][7].coarse = 20000;
		}
	}
	assert(smooth);
	assert(a.index > start);
	if (iq->slot)
		assert(st.settings.focus == 0);
	else
		assert(a.af.locked && st.settings.focus == iq->focus[8]);
	st.green_sum = 40500;
	st.valid = 0;
	for (; st.frame < 400; st.frame++) {
		p = aiq_process(&a, &st);
		assert(p);
		st.settings = p->settings;
	}
	assert(a.index < start);
	smoothing_test(iq);
	if (!iq->slot) {
		measure_test();
		focus_test(&a, &st);
	}
	printf("%s: IQ validation, 3A, manual controls and calibration OK\n", sensor_names[iq->slot]);
}

static void write_words(const void *data, size_t size)
{
	assert(fwrite(data, 1, size, stdout) == size);
}

static void replay(struct iq_profile *iq)
{
	int32_t entry[5];
	struct aiq a = { .profile = iq, .params = iq->base };

	while (fread(entry, sizeof(entry), 1, stdin) == 1) {
		struct redmi_isp_params *p = &a.params;

		p->settings.red = entry[0];
		p->settings.blue = entry[1];
		a.lv = entry[2];
		a.cct = entry[3];
		aiq_color(&a);
		iq_interpolate(iq, entry[4], p);
		write_words(p->ccm, sizeof(p->ccm));
		write_words(&p->settings.hlr, sizeof(p->settings.hlr));
		write_words(p->settings.black_delta, sizeof(p->settings.black_delta));
		write_words(p->obc, sizeof(p->obc));
		write_words(p->dm, sizeof(p->dm));
		write_words(p->ynr, sizeof(p->ynr));
		write_words(p->bpc, sizeof(p->bpc));
		write_words(p->cnr, sizeof(p->cnr));
		write_words(p->abf, sizeof(p->abf));
		write_words(p->ccr, sizeof(p->ccr));
		write_words(p->ee, sizeof(p->ee));
		write_words(p->ynr_lut, sizeof(p->ynr_lut));
	}
	assert(feof(stdin));
}

int main(int argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "--lsc")) {
		uint16_t grid[900], out[REDMI_LSC_WORDS];
		unsigned flip;

		while (fread(&flip, sizeof(flip), 1, stdin) == 1) {
			assert(fread(grid, sizeof(grid), 1, stdin) == 1);
			assert(lsc_convert(out, grid, flip));
			write_words(out, sizeof(out));
		}
		return ferror(stdin) != 0;
	}
	if (argc != 3 && argc != 4)
		return 2;
	int slot = sensor_id(argv[1]);
	char error[IQ_ERR];
	struct iq_profile *iq = iq_load(argv[2], slot, error);
	if (!iq) {
		fprintf(stderr, "%s\n", error);
		return 1;
	}
	if (argc == 4 && !strcmp(argv[3], "--replay"))
		replay(iq);
	else
		selftest(iq);
	iq_free(iq);
	return 0;
}
