// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include "../power/l83-policy.h"

static struct l83_sample sample(void)
{
	return (struct l83_sample){
		.temp = 250, .mv = 3900, .ma = 1000, .soc = 50,
		.vbus = 9000, .known_cycles = true,
	};
}

static void warm_hvdcp(struct l83_policy *p, struct l83_sample *s)
{
	int i;

	for (i = 0; i < 4; i++)
		assert(l83_step(p, s, L83_PORT_HVDCP));
	assert(p->jeita_fcc == 3600 && p->fcc == 3600);
}

static void test_source_limits(void)
{
	struct l83_policy p = {0};
	struct l83_sample s = sample();

	/* JEITA FCC voter starts at zero and walks at 1 A/s. */
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && p.fcc == 1000);
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && p.fcc == 2000);
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && p.fcc == 3000);
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && p.fcc == 3600);
	assert(p.input == 2050 && p.cv == 4450);

	/* Thermal caps take effect immediately and disappear immediately; they
	 * do not share the JEITA voter's ramp state.
	 */
	s.level = 1;
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && p.fcc == 3400);
	s.level = 0;
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && p.fcc == 3600);
	s.level = 15;
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && p.fcc == 500);
	s.level = -16; /* -1 - (-16) = index 15 */
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && p.fcc == 500);
	s.level = -17;
	assert(!l83_step(&p, &s, L83_PORT_HVDCP));
	s.level = 0;

	/* 11 W negotiation and the second 0x0c source's qualified ceiling. */
	s.qc11 = true;
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && p.fcc == 2400 && p.input == 1400);
	s.qc11 = false;
	s.compatible = true;
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && p.fcc == 1984 && p.input == 1500);
	s.compatible = false;

	/* Android's Basic charger applies these port profiles. */
	assert(l83_step(&p, &s, L83_PORT_DCP) && p.fcc == 2000 && p.input == 2050);
	s.level = 15;
	assert(l83_step(&p, &s, L83_PORT_DCP) && p.fcc == 1200);
	s.level = 0;
	assert(l83_step(&p, &s, L83_CDP) && p.fcc == 1500 && p.input == 1500);
	assert(l83_step(&p, &s, L83_FLOAT) && p.fcc == 1000 && p.input == 1000);
	assert(l83_step(&p, &s, L83_NONSTANDARD) && p.fcc == 1000 && p.input == 1000);
	s.vbus = 5000;
	assert(l83_step(&p, &s, L83_SDP) && p.fcc == 512 && p.input == 500);

	/* HVDCP classified at 5 V is still the vendor's HVDCP path, protected by
	 * the 2.05 A input limit. Overall VBUS OVP remains the DTS 14.5 V.
	 */
	s.vbus = 5000;
	s.level = 0;
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && p.fcc == 3600 && p.input == 2050);
	s.vbus = 14500;
	assert(l83_step(&p, &s, L83_PORT_HVDCP));
	s.vbus = 14501;
	assert(!l83_step(&p, &s, L83_PORT_HVDCP));
	s.vbus = 4399;
	assert(!l83_step(&p, &s, L83_PORT_HVDCP));
	s.vbus = 5000;
	assert(!l83_step(&p, &s, L83_OTG));
	assert(!l83_step(&p, &s, L83_NONE));
}

static void test_aging_and_jeita(void)
{
	struct l83_policy p = {0};
	struct l83_sample s = sample();

	s.cycles = 0;
	assert(l83_age_cv(&s) == 4450);
	s.cycles = 1;
	assert(l83_age_cv(&s) == 4450);
	s.cycles = 99;
	assert(l83_age_cv(&s) == 4450);
	s.cycles = 100;
	assert(l83_age_cv(&s) == 4434);
	s.cycles = 299;
	assert(l83_age_cv(&s) == 4434);
	s.cycles = 300;
	assert(l83_age_cv(&s) == 4418);
	s.known_cycles = false;
	assert(l83_age_cv(&s) == 4418);
	s = sample();

	warm_hvdcp(&p, &s);

	/* 5 C forward and fallback hysteresis in handle_jeita_charge(). */
	s.temp = 471;
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && p.band == 4 && p.cv == 4450);
	s.temp = 476;
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && p.band == 6 && p.cv == 4100);
	s.temp = 466;
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && p.band == 6 && p.cv == 4100);
	s.temp = 465;
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && p.band == 5 && p.cv == 4450);

	/* Cooling across a FCC band ramps down at 1 A/s. */
	s.temp = 0;
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && p.band == 5); /* held by 5 C fallback */
	s.temp = -6;
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && p.band == 0 && p.fcc == 2600);
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && p.fcc == 1600);
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && p.fcc == 704);

	/* Cold/hot stop thresholds and their recovery hysteresis. */
	s.temp = -101;
	assert(!l83_step(&p, &s, L83_PORT_HVDCP) && p.cold);
	s.temp = -81;
	assert(!l83_step(&p, &s, L83_PORT_HVDCP) && p.cold);
	s.temp = -80;
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && !p.cold);
	s.temp = 600;
	assert(!l83_step(&p, &s, L83_PORT_HVDCP) && p.hot);
	s.temp = 580;
	assert(!l83_step(&p, &s, L83_PORT_HVDCP) && p.hot);
	s.temp = 579;
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && !p.hot);
	s.temp = 250;
}

static void test_ovp_night_and_termination(void)
{
	struct l83_policy p = {0};
	struct l83_sample s = sample();
	int i;

	/* OVP and its 470 C / 4050 mV release conditions. */
	s.temp = 480;
	s.mv = 4151;
	assert(!l83_step(&p, &s, L83_PORT_HVDCP) && p.ovp);
	s.mv = 4100;
	assert(!l83_step(&p, &s, L83_PORT_HVDCP) && p.ovp);
	s.mv = 4050;
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && !p.ovp && p.cv == 4100);
	s.temp = 469;
	s.mv = 4151;
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && !p.ovp);

	p = (struct l83_policy){0};
	s = sample();
	warm_hvdcp(&p, &s);

	/* Night charging holds at 80%, resumes at 75%, and restores the cap
	 * immediately rather than ramping from zero.
	 */
	s.night = true;
	s.soc = 80;
	assert(!l83_step(&p, &s, L83_PORT_HVDCP) && p.fcc == 0);
	s.soc = 76;
	assert(!l83_step(&p, &s, L83_PORT_HVDCP) && p.fcc == 0);
	s.soc = 75;
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && p.fcc == 3600);
	s.night = false;
	s.soc = 80;
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && p.fcc == 3600);

	/* Six consecutive full samples, then 15 samples 50 mV below FV. */
	s.soc = 100;
	s.mv = 4450;
	s.ma = 450;
	for (i = 0; i < 5; i++)
		assert(l83_step(&p, &s, L83_PORT_HVDCP) && !p.full);
	assert(!l83_step(&p, &s, L83_PORT_HVDCP) && p.full);
	s.mv = 4400;
	for (i = 0; i < 14; i++)
		assert(!l83_step(&p, &s, L83_PORT_HVDCP) && p.full);
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && !p.full);

	/* A 99% sample with temperature <=46 C also ends the full state. */
	s.mv = 4450;
	s.ma = 450;
	for (i = 0; i < 5; i++)
		assert(l83_step(&p, &s, L83_PORT_HVDCP));
	assert(!l83_step(&p, &s, L83_PORT_HVDCP));
	assert(p.full);
	s.temp = 460;
	s.soc = 99;
	assert(l83_step(&p, &s, L83_PORT_HVDCP) && !p.full);
}

int main(void)
{
	test_source_limits();
	test_aging_and_jeita();
	test_ovp_night_and_termination();
	puts("L83 charging: Android port limits, aging, JEITA, thermal, OVP, night, termination and recharge OK");
	return 0;
}
