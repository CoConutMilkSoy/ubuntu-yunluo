// SPDX-License-Identifier: GPL-3.0-only
/* Parse a complete, typed IQ file before publishing it to the frame thread. */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <openssl/sha.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "aiq.h"

const char *const sensor_names[] = { "gc08a3", "hi846" };

#define IQ_FIELD(group, key, index, low, bits) ID_##key
enum field_id {
#include "iq-fields.h"
	ID_ZERO, ID_ONE,
};
#undef IQ_FIELD
#define IQ_FIELD(group, key, index, low, bits) \
	{ #group, #key, offsetof(struct redmi_isp_params, group[index]), low, bits }
static const struct iq_field fields[] = {
#include "iq-fields.h"
};
#undef IQ_FIELD

struct slope {
	enum field_id dest, x0, x1, y0, y1;
	int scale, low, high;
};

#define SLOPE(dest, x0, x1, y0, y1, scale, low, high) \
	{ ID_##dest, ID_##x0, ID_##x1, ID_##y0, ID_##y1, scale, low, high }
static const struct slope slopes[] = {
#include "iq-slopes.h"
};
#undef SLOPE

int sensor_id(const char *name)
{
	if (name)
		for (unsigned i = 0; i < SENSOR_COUNT; i++)
			if (!strcmp(name, sensor_names[i]))
				return i;
	return -1;
}

bool iq_digest(json_t *doc, char digest[IQ_DIGEST])
{
	unsigned char hash[SHA256_DIGEST_LENGTH];
	char *text = json_dumps(doc, IQ_CANONICAL);
	size_t length = text ? strlen(text) : 0;
	bool ok = length && length < IQ_LIMIT && SHA256((const unsigned char *)text, length, hash);

	free(text);
	if (ok)
		for (unsigned i = 0; i < sizeof(hash); i++)
			snprintf(digest + 2 * i, 3, "%02x", hash[i]);
	return ok;
}

static bool integer(json_t *v, int64_t lo, int64_t hi)
{
	return json_is_integer(v) && json_integer_value(v) >= lo && json_integer_value(v) <= hi;
}

static bool vector(json_t *a, unsigned count, int lo, int hi)
{
	if (json_array_size(a) != count)
		return false;
	for (unsigned i = 0; i < count; i++)
		if (!integer(json_array_get(a, i), lo, hi))
			return false;
	return true;
}

static int element(json_t *a, unsigned i)
{
	return json_integer_value(json_array_get(a, i));
}

static bool axis(json_t *values, int *out, unsigned n, int min, int max)
{
	if (!vector(values, n, min, max))
		return false;
	for (unsigned i = 0; i < n; ++i) {
		out[i] = element(values, i);
		if (i && out[i] <= out[i - 1])
			return false;
	}
	return true;
}

static bool parse_exposure(struct iq_profile *iq, json_t *ae)
{
	json_t *target = json_object_get(ae, "target");
	json_t *table = json_object_get(ae, "program");
	json_t *curve = json_object_get(ae, "curve");
	bool front = iq->slot == 1;
	unsigned line = front ? 3800 : 3640;
	unsigned clock = front ? 288000000 : 280000000;

	json_t *max_bv = json_object_get(ae, "max_bv");
	if ((json_object_size(ae) != 3 && json_object_size(ae) != 4) ||
	    !integer(max_bv, -100, 200) || !integer(target, 1, 220) ||
	    json_array_size(table) < 2 || json_array_size(table) > MAX_AE)
		return false;
	iq->target = json_integer_value(target);
	iq->max_bv = json_integer_value(max_bv);
	iq->count = json_array_size(table);
	for (unsigned i = 0; i < iq->count; i++) {
		struct exposure *e = &iq->program[i];
		json_t *row = json_array_get(table, i);

		if (json_array_size(row) != 3 || !integer(json_array_get(row, 0), 1, 33000) ||
		    !integer(json_array_get(row, 1), 1024, 16384) ||
		    !integer(json_array_get(row, 2), 1024, 2560))
			return false;
		e->us = element(row, 0);
		e->lines = lround((double)e->us * clock / (line * 1000000.0));
		if (e->lines < (front ? 6U : 2U) || e->lines > (front ? 2520U : 2532U) ||
		    element(row, 1) % (front ? 64 : 16))
			return false;
		e->analogue = element(row, 1) / 16;
		e->digital = element(row, 2);
		e->energy = (double)e->us * e->analogue * e->digital;
		if (i && e->energy < iq->program[i - 1].energy)
			return false;
	}
	if (!curve)
		return true;
	json_t *exposure = json_object_get(curve, "exp_level_us");
	json_t *setpoint = json_object_get(curve, "setpoint_q8");
	unsigned count = json_array_size(exposure);

	if (!json_is_object(curve) || json_object_size(curve) != 2 ||
	    count < 2 || count > MAX_AE_CURVE || json_array_size(setpoint) != count)
		return false;
	long long previous = -1;
	for (unsigned i = 0; i < count; i++) {
		json_t *x = json_array_get(exposure, i);
		json_t *y = json_array_get(setpoint, i);

		if (!integer(x, 0, 4096000000LL) || !integer(y, 256, 65280) ||
		    (i && json_integer_value(x) <= previous))
			return false;
		previous = json_integer_value(x);
		iq->curve_exposure[i] = json_integer_value(x) / 1e6;
		iq->curve_luma[i] = json_integer_value(y) / 256.0;
	}
	iq->curve_count = count;
	return true;
}

static bool gains(json_t *row, struct gain *g)
{
	if (!vector(row, 3, 256, 2048))
		return false;
	*g = (struct gain){ element(row, 0), element(row, 1), element(row, 2) };
	return true;
}

static bool parse_awb(struct iq_profile *iq, json_t *awb)
{
	json_t *use_cal = json_object_get(awb, "calibrate");
	json_t *lights = json_object_get(awb, "illuminants");

	if (json_object_size(awb) != 3 || !json_is_boolean(use_cal) ||
	    json_array_size(lights) < 2 || json_array_size(lights) > MAX_WB)
		return false;
	iq->calibrate = json_is_true(use_cal);
	iq->lights = json_array_size(lights);
	if (!axis(json_object_get(awb, "cct"), iq->cct, iq->lights, 1000, 15000))
		return false;
	for (unsigned i = 0; i < iq->lights; i++) {
		struct gain *g = &iq->wb[i];

		if (!gains(json_array_get(lights, i), g))
			return false;
		if (i && g->r * g[-1].g == g[-1].r * g->g &&
		    g->b * g[-1].g == g[-1].b * g->g)
			return false;
	}
	return true;
}

static bool matrices(json_t *values, int out[CCM_COUNT][9])
{
	if (json_array_size(values) != CCM_COUNT)
		return false;
	for (unsigned i = 0; i < CCM_COUNT; i++) {
		json_t *row = json_array_get(values, i);

		if (!vector(row, 9, -4096, 4095))
			return false;
		for (unsigned j = 0; j < 9; ++j)
			out[i][j] = element(row, j);
	}
	return true;
}

static bool parse_color(struct iq_profile *iq, json_t *ccm)
{
	json_t *automatic = json_object_get(ccm, "auto");
	json_t *matrix = json_object_get(ccm, "matrix");
	json_t *table = json_object_get(ccm, "matrices");
	json_t *lights = json_object_get(ccm, "illuminants");

	json_t *weights = json_object_get(ccm, "weights");
	json_t *overrides = json_object_get(ccm, "overrides");
	bool assigned[LV_COUNT] = {};
	if (json_object_size(ccm) != 7 || !json_is_boolean(automatic) ||
	    !vector(matrix, 9, -4096, 4095) || !vector(weights, 3, 0, 255) ||
	    !element(weights, 0) || !json_is_array(overrides) ||
	    json_array_size(overrides) >= LV_COUNT || json_array_size(lights) != CCM_COUNT ||
	    !axis(json_object_get(ccm, "lv"), iq->lv, LV_COUNT, -200, 300) ||
	    !matrices(table, iq->matrices[0]))
		return false;
	iq->auto_ccm = json_is_true(automatic);
	for (unsigned i = 0; i < 3; ++i)
		iq->weights[i] = element(weights, i);
	for (unsigned j = 0; j < 9; ++j)
		iq->base.ccm[j] = element(matrix, j);
	for (unsigned i = 0; i < CCM_COUNT; ++i) {
		if (!gains(json_array_get(lights, i), &iq->ccm_lights[i]) ||
		    iq->ccm_lights[i].g != 512 ||
		    (i && iq->ccm_lights[i].r < iq->ccm_lights[i - 1].r))
			return false;
	}
	if (iq->ccm_lights[0].r >= iq->ccm_lights[CCM_COUNT - 1].r ||
	    iq->ccm_lights[0].b <= iq->ccm_lights[CCM_COUNT - 1].b)
		return false;
	for (unsigned i = 1; i < LV_COUNT; ++i)
		memcpy(iq->matrices[i], iq->matrices[0], sizeof(iq->matrices[0]));
	for (unsigned i = 0; i < json_array_size(overrides); ++i) {
		json_t *entry = json_array_get(overrides, i);
		json_t *lv = json_object_get(entry, "lv");
		unsigned j = 1;

		if (json_object_size(entry) != 2 || !json_is_integer(lv))
			return false;
		while (j < LV_COUNT && iq->lv[j] != json_integer_value(lv))
			++j;
		if (j == LV_COUNT || assigned[j] ||
		    !matrices(json_object_get(entry, "matrices"), iq->matrices[j]))
			return false;
		assigned[j] = true;
	}
	return true;
}

static bool parse_hlr(struct iq_profile *iq, json_t *hlr)
{
	json_t *grid = json_object_get(hlr, "grid");

	if (json_object_size(hlr) != 3 || json_array_size(grid) != 12 ||
	    !axis(json_object_get(hlr, "lv"), iq->hlr_lv, 4, 0, 300) ||
	    !axis(json_object_get(hlr, "cct"), iq->hlr_cct, 3, 1000, 15000))
		return false;
	for (unsigned i = 0; i < 12; i++) {
		json_t *row = json_array_get(grid, i);

		if (!vector(row, 3, 0, 31) || element(row, 2) > 7)
			return false;
		for (unsigned j = 0; j < 3; j++)
			iq->hlr_grid[i / 4][i % 4][j] = element(row, j);
	}
	return true;
}

static bool parse_lsc(struct iq_profile *iq, json_t *lsc)
{
	const char *source = json_string_value(json_object_get(lsc, "source"));
	json_t *ratio = json_object_get(lsc, "ratio");

	if (json_object_size(lsc) != 2 || !integer(ratio, 0, 32) || !source ||
	    (strcmp(source, "eeprom") && strcmp(source, "off")))
		return false;
	iq->base.settings.lsc = !strcmp(source, "eeprom") ? json_integer_value(ratio) : 0;
	return true;
}

static bool parse_lut(struct iq_profile *iq, json_t *table)
{
	size_t count = json_array_size(table);

	if (count != 1 && count != ISO_COUNT)
		return false;
	iq->dynamic_lut = count > 1;
	for (size_t i = 0; i < count; i++) {
		json_t *row = json_array_get(table, i);

		if (!vector(row, 256, 0, 0x7fff7fff))
			return false;
		for (unsigned j = 0; j < 256; j++) {
			uint32_t value = element(row, j);

			if (value & 0x80008000)
				return false;
			iq->lut[i][j] = value;
		}
	}
	memcpy(iq->base.ynr_lut, iq->lut[0], sizeof(iq->base.ynr_lut));
	return true;
}

static void set_field(struct redmi_isp_params *p, const struct iq_field *field, uint32_t value)
{
	uint32_t *word = (uint32_t *)((uint8_t *)p + field->offset);
	uint32_t mask = ((1u << field->width) - 1) << field->shift;

	*word = (*word & ~mask) | ((value << field->shift) & mask);
}

static bool parse_fields(struct iq_profile *iq, char error[IQ_ERR])
{
	unsigned groups = 0;

	iq->curves = calloc(ARRAY_LEN(fields), sizeof(*iq->curves));
	if (!iq->curves)
		return false;
	for (unsigned i = 0; i < ARRAY_LEN(fields);) {
		const char *group = fields[i].group;
		json_t *object = json_object_get(iq->doc, group);
		unsigned begin = i;

		while (i < ARRAY_LEN(fields) && !strcmp(fields[i].group, group)) {
			const struct iq_field *field = &fields[i++];
			json_t *v = json_object_get(object, field->name);
			unsigned max = (1u << field->width) - 1;

			if (integer(v, 0, max)) {
				set_field(&iq->base, field, json_integer_value(v));
			} else if (vector(v, ISO_COUNT, 0, max)) {
				struct iq_curve *curve = &iq->curves[iq->num_curves++];

				curve->field = field;
				for (unsigned j = 0; j < ISO_COUNT; j++)
					curve->values[j] = element(v, j);
				set_field(&iq->base, field, curve->values[0]);
			} else {
				snprintf(error, IQ_ERR, "%s.%s requires 0..%u or %d ISO points",
					 group, field->name, max, ISO_COUNT);
				return false;
			}
		}
		if (json_object_size(object) != i - begin) {
			snprintf(error, IQ_ERR, "Unknown %s field", group);
			return false;
		}
		groups++;
	}
	if (json_object_size(iq->doc) != 15 + groups) {
		snprintf(error, IQ_ERR, "Unknown IQ key");
		return false;
	}
	return true;
}

void iq_free(struct iq_profile *profile)
{
	if (profile) {
		free(profile->curves);
		json_decref(profile->doc);
		free(profile);
	}
}

struct iq_profile *iq_parse(json_t *doc, int slot, char error[IQ_ERR])
{
	struct iq_profile *iq = calloc(1, sizeof(*iq));
	json_t *black = json_object_get(doc, "black");
	json_t *af = json_object_get(doc, "af");
	json_t *positions = json_object_get(af, "positions");
	json_t *gamma = json_object_get(doc, "gamma");
	json_t *iso = json_object_get(doc, "iso");
	const char *mode = json_string_value(json_object_get(doc, "mode"));
	const char *field = "allocation";
	char tag[9] = {};

	if (!iq)
		goto fail;
	iq->doc = json_incref(doc);
	iq->slot = slot;
	field = "sensor/mode/version";
	if (slot < 0 || slot >= SENSOR_COUNT || !mode || strcmp(mode, "1632x1224") ||
	    !integer(json_object_get(doc, "version"), 1, 1) ||
	    sensor_id(json_string_value(json_object_get(doc, "sensor"))) != slot)
		goto fail;
	field = "ae.program, ae.target or ae.curve";
	if (!parse_exposure(iq, json_object_get(doc, "ae")))
		goto fail;
	field = "awb";
	if (!parse_awb(iq, json_object_get(doc, "awb")))
		goto fail;
	field = "af.positions";
	if (json_object_size(af) != 1 || !json_is_array(positions) ||
	    !vector(positions, slot ? 0 : AF_STEPS, 214, 420))
		goto fail;
	for (unsigned i = 0; i < json_array_size(positions); i++) {
		iq->focus[i] = element(positions, i);
		if (i && iq->focus[i] <= iq->focus[i - 1])
			goto fail;
	}
	field = "lsc";
	if (!parse_lsc(iq, json_object_get(doc, field)))
		goto fail;
	field = "ccm";
	if (!parse_color(iq, json_object_get(doc, field)))
		goto fail;
	field = "hlr";
	if (!parse_hlr(iq, json_object_get(doc, field)))
		goto fail;
	field = "auto_slopes";
	if (!json_is_boolean(json_object_get(doc, field)))
		goto fail;
	iq->auto_slopes = json_is_true(json_object_get(doc, field));
	field = "black";
	if (!integer(black, 0, 63))
		goto fail;
	iq->base.settings.black = json_integer_value(black);
	field = "black_delta";
	json_t *deltas = json_object_get(doc, field);
	if (json_array_size(deltas) != ISO_COUNT)
		goto fail;
	for (unsigned i = 0; i < ISO_COUNT; i++) {
		json_t *row = json_array_get(deltas, i);
		if (!vector(row, 4, -16, 16))
			goto fail;
		for (unsigned j = 0; j < 4; ++j)
			iq->black_delta[i][j] = element(row, j);
	}
	field = "gamma";
	if (!vector(gamma, 192, 0, 1023))
		goto fail;
	for (unsigned i = 0; i < 192; i++) {
		iq->base.gamma[i] = element(gamma, i);
		if (i && iq->base.gamma[i] < iq->base.gamma[i - 1])
			goto fail;
	}
	field = "iso";
	if (!vector(iso, ISO_COUNT, 1, 102400))
		goto fail;
	for (unsigned i = 0; i < ISO_COUNT; i++) {
		iq->iso[i] = element(iso, i);
		if (i && iq->iso[i] <= iq->iso[i - 1])
			goto fail;
	}
	field = "ynr_lut";
	if (!parse_lut(iq, json_object_get(doc, field)))
		goto fail;
	field = "ISO coefficients";
	error[0] = 0;
	if (!parse_fields(iq, error)) {
		if (*error) {
			iq_free(iq);
			return NULL;
		}
		goto fail;
	}
	field = "profile digest";
	if (!iq_digest(doc, iq->digest))
		goto fail;
	memcpy(tag, iq->digest, 8);
	iq->base.settings.profile = strtoul(tag, NULL, 16);
	iq->base.settings.version = REDMI_ISP_ABI;
	iq->base.settings.slot = slot;
	return iq;
fail:
	snprintf(error, IQ_ERR, "Invalid %s", field);
	iq_free(iq);
	return NULL;
}

struct iq_profile *iq_load(const char *file, int slot, char error[IQ_ERR])
{
	struct stat st;
	json_error_t parse;
	json_auto_t *doc = NULL;
	int fd = open(file, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);

	if (fd < 0) {
		snprintf(error, IQ_ERR, "%s", strerror(errno));
		return NULL;
	}
	if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > IQ_LIMIT) {
		close(fd);
		snprintf(error, IQ_ERR, "Expected a regular IQ file up to %u bytes", IQ_LIMIT);
		return NULL;
	}
	doc = json_loadfd(fd, JSON_REJECT_DUPLICATES, &parse);
	close(fd);
	if (!doc) {
		snprintf(error, IQ_ERR, "JSON line %d: %.160s", parse.line, parse.text);
		return NULL;
	}
	return iq_parse(doc, slot, error);
}

static int value(const struct redmi_isp_params *p, enum field_id id)
{
	if (id == ID_ZERO || id == ID_ONE)
		return id == ID_ONE;
	const struct iq_field *f = &fields[id];
	const uint32_t *word = (const uint32_t *)((const uint8_t *)p + f->offset);
	return (*word >> f->shift) & ((1U << f->width) - 1);
}

static void derive_slopes(struct redmi_isp_params *p)
{
	for (unsigned i = 0; i < ARRAY_LEN(slopes); i++) {
		const struct slope *s = &slopes[i];
		int dx = value(p, s->x1) - value(p, s->x0);
		int dy = value(p, s->y1) - value(p, s->y0);
		int slope;

		if (s->dest == ID_EE_GLUT_S1 && !dx)
			slope = 0;
		else if (s->scale == 16 && !dx)
			slope = dy > 0 ? s->high : dy < 0 ? s->low : 0;
		else {
			if (s->scale != 16 && dx < 1)
				dx = 1;
			slope = lround((double)dy * s->scale / dx);
		}
		if (slope < s->low)
			slope = s->low;
		if (slope > s->high)
			slope = s->high;
		/* YNR SL2 carries a five-bit signed slope in a six-bit slot. */
		if (s->low == -15)
			slope &= 31;
		set_field(p, &fields[s->dest], slope);
	}
	set_field(p, &fields[ID_YNR_SL2_SP3], value(p, ID_YNR_SL2_SP3) & 31);
}

static uint32_t interpolate(uint32_t a, uint32_t b, double low)
{
	return (uint32_t)(a * low + b * (1.0 - low) + .5);
}

void iq_interpolate(const struct iq_profile *iq, unsigned iso, struct redmi_isp_params *p)
{
	unsigned lo = 0;

	while (lo + 2 < ISO_COUNT && iso > iq->iso[lo + 1])
		lo++;
	unsigned den = iq->iso[lo + 1] - iq->iso[lo];
	unsigned num = iso <= iq->iso[lo] ? 0 :
		       iso >= iq->iso[lo + 1] ? den : iso - iq->iso[lo];
	double low = (double)(den - num) / den;
	for (unsigned i = 0; i < 4; i++)
		p->settings.black_delta[i] = (int)interpolate(16 + iq->black_delta[lo][i],
				16 + iq->black_delta[lo + 1][i], low) - 16;
	for (unsigned i = 0; i < iq->num_curves; i++) {
		const struct iq_curve *curve = &iq->curves[i];

		set_field(p, curve->field, interpolate(curve->values[lo], curve->values[lo + 1], low));
	}
	if (iq->auto_slopes)
		derive_slopes(p);
	if (!iq->dynamic_lut)
		return;
	/* Each LUT word contains six 5-bit fields separated into two halves. */
	for (unsigned i = 0; i < 256; i++) {
		uint32_t a = iq->lut[lo][i], b = iq->lut[lo + 1][i], result = 0;

		for (unsigned j = 0; j < 6; j++) {
			unsigned shift = j * 5 + (j >= 3);
			result |= interpolate((a >> shift) & 31, (b >> shift) & 31,
					      low) << shift;
		}
		p->ynr_lut[i] = result;
	}
}
