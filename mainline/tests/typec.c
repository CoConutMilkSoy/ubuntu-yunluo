// SPDX-License-Identifier: GPL-2.0-only
/* L83 fallback traces and independent BQ boost interlocks. */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include "../power/l83-port.h"

static struct l83_drp settled(void)
{
	struct l83_drp drp = {0};
	int i;

	for (i = 0; i < 4; i++) {
		assert(l83_observe(&drp, 85 * i, 0x24, 0, 0x72, 0) ==
		       (i == 3 ? L83_SETTLE : L83_CONFIRM));
		if (i < 3) {
			assert(l83_observe(&drp, 85 * i + 2, 0x24, 0, 0x72, 0) == L83_CONFIRM);
			assert(l83_observe(&drp, 85 * i + 8, 0x24, 0, 0xb2, 0) == L83_CONFIRM);
		}
	}
	assert(drp.pulses == 4);
	return drp;
}

int main(void)
{
	struct l83_drp drp = {0};
	int t, r;

	for (t = 0; t < 2400; t++)
		assert(l83_observe(&drp, t * 8, 0x24, 0, t % 2 ? 0xf2 : 0xb2, 0) == L83_IDLE);
	for (t = 0; t < 1800; t++)
		assert(l83_observe(&drp, t, 0x24, 0, 0x72, 0) != L83_REQUEST);
	drp = settled();
	assert(l83_observe(&drp, 334, 0x24, 0, 0xb2, 0) == L83_SETTLE);
	assert(l83_observe(&drp, 335, 0x24, 0, 0xb2, 0) == L83_REQUEST);
	assert(l83_observe(&drp, 336, 0x24, 0, 0xb2, 0) == L83_IDLE);
	drp = settled();
	assert(l83_observe(&drp, 500, 0x24, 0, 0x72, 0) == L83_IDLE);
	drp = settled();
	assert(l83_observe(&drp, 335, 0x24, 0, 0x72, 1) == L83_IDLE);
	drp = settled();
	assert(l83_observe(&drp, 335, 0x24, 0, -5, 0) == L83_IDLE);
	drp = settled();
	assert(l83_observe(&drp, 335, 0x24, 0, 0x72, -5) == L83_IDLE);
	for (r = 1; r <= 255; ++r) {
		drp = settled();
		assert(l83_observe(&drp, 335, 0x24, r, 0x72, 0) == L83_IDLE);
		assert(l83_boost_safe(0x16, 0x24, r, 0, 0, 0) == (r == 5 || r == 6));
		assert(!l83_boost_safe(0x16, 0x24, r, 0, 4, 0));
		assert(!l83_boost_safe(0x16, 0x24, r, 0, 0, 0x80));
	}
	for (r = 0; r <= 255; ++r) {
		assert(l83_boost_safe(0x16, 0x24, 0, r, 0, 0) == !(r & 0x20));
		assert(l83_boost_safe(0x16, 0x24, 0, 0, r, 0) == !(r & 0xe4));
		assert(l83_boost_safe(0x16, 0x24, 0, 0, 0, r) == !(r & 0x80));
		assert(l83_boost_safe(r, 0x24, 0, 0, 0, 0) == (r == 0x16));
		assert(l83_boost_safe(0x16, r, 0, 0, 0, 0) == (r == 0x24));
	}
	assert(!l83_boost_safe(0x16, 0x24, 0, -5, 0, 0));
	assert(!l83_boost_safe(0x16, 0x24, 0, 0, -5, 0));
	assert(!l83_boost_safe(0x16, 0x24, 0, 0, 0, -5));
	puts("L83 Type-C: open, DRP, debounce, timeout, CC and VBUS interlocks OK");
	return 0;
}
