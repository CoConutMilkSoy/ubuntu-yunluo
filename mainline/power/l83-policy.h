/* SPDX-License-Identifier: GPL-2.0-only */
/* Xiaomi L83 charging policy.
 *
 * Parameters come from xiaomi-mt6789-common.dtsi and the execution order
 * follows step_jeita_charge.c / mtk_basic_charger.c in the 5.10 kernel.
 * Temperatures are deci-C, currents mA and voltages mV. One step is intended
 * to run per second, independent of the faster USB detection poll.
 */
#ifndef L83_POLICY_H
#define L83_POLICY_H

enum l83_port {
	L83_NONE, L83_SDP, L83_CDP, L83_PORT_DCP, L83_PORT_HVDCP,
	L83_FLOAT, L83_NONSTANDARD, L83_OTG,
};

struct l83_sample {
	int temp, mv, ma, soc, cycles, level, vbus;
	bool known_cycles, night, qc11, compatible;
};

struct l83_policy {
	int band, jeita_fcc, fcc, cv, input;
	int full_count, recharge_count;
	bool initialized, cold, hot, ovp, full, night_hold;
};

static int l83_min(int a, int b)
{
	return a < b ? a : b;
}

/* get_index() in step_jeita_charge.c. The DTS step_* hysteresis values are
 * parsed by the vendor driver but never used; JEITA uses 5/5 deci-C.
 */
static int l83_band(int t, int previous, bool initial)
{
	static const int upper[] = { 0, 50, 100, 150, 350, 470, 600 };
	int band = 0;

	while (band < 6 && t > upper[band])
		band++;
	if (!initial) {
		if (band > previous && t < upper[band - 1] + 1 + 5)
			return previous;
		if (band < previous && t > upper[band] - 5)
			return previous;
	}
	return band;
}

/* monitor_dynamic_mivr(). Android starts this table at the newest level.
 * The board's Android cycle history is unavailable, so an unknown history
 * uses the factory's lowest (safest) constant-voltage level.
 */
static int l83_age_cv(const struct l83_sample *s)
{
	if (!s->known_cycles || s->cycles >= 300)
		return 4418;
	return s->cycles >= 100 ? 4434 : 4450;
}

/* check_full_recharge(). */
static void l83_termination(struct l83_policy *p, const struct l83_sample *s)
{
	if (p->full) {
		p->full_count = 0;
		p->recharge_count = s->mv <= p->cv - 50 ?
				    p->recharge_count + 1 : 0;
		if (p->recharge_count >= 15 ||
		    (s->soc <= 99 && s->temp <= 460)) {
			p->full = false;
			p->recharge_count = 0;
		}
		return;
	}

	p->recharge_count = 0;
	if ((s->soc == 100 && s->mv >= p->cv && s->ma <= 450) ||
	    (s->mv >= p->cv - 20 && s->ma <= 480 && s->temp >= 480)) {
		if (++p->full_count >= 6) {
			p->full_count = 0;
			p->full = true;
		}
	} else {
		p->full_count = 0;
	}
}

/* monitor_jeita_descent(): the JEITA FCC voter walks by 1 A per second
 * toward the current temperature-band target. It is independent of the
 * source/thermal caps; those caps still take effect through the final min().
 */
static void l83_jeita_descent(struct l83_policy *p, int target)
{
	if (p->jeita_fcc >= target + 1000)
		p->jeita_fcc -= 1000;
	else if (p->jeita_fcc >= target - 1000)
		p->jeita_fcc = target;
	else
		p->jeita_fcc += 1000;
}

static bool l83_step(struct l83_policy *p, const struct l83_sample *s, int port)
{
	/* jeita_fcc_cfg low/high columns are identical on L83. */
	static const int fcc[] = { 704, 704, 2340, 3600, 3600, 3600, 3600 };
	static const int dcp[] = { 2000, 1800, 1800, 1800, 1800, 1800, 1800, 1800,
				   1800, 1800, 1800, 1800, 1700, 1600, 1400, 1200 };
	static const int qc[] = { 3600, 3400, 3200, 3000, 2800, 2600, 2400, 2200,
				  2000, 1800, 1600, 1400, 500, 500, 500, 500 };
	int age_cv, base_input, base_fcc, thermal_fcc, target;
	int level = s->level;
	bool initial = !p->initialized;

	if (level < -16 || level > 15 || s->soc < 0 || s->soc > 100 ||
	    s->mv < 2500 || s->mv > 4600 || s->cycles < 0 ||
	    s->cycles > 100000 || s->vbus < 4400 || s->vbus > 14500 ||
	    port <= L83_NONE || port >= L83_OTG)
		return false;
	if (level < 0)
		level = -1 - level;

	/* check_full_recharge() runs before the new thermal/FV votes are used. */
	if (!initial)
		l83_termination(p, s);

	/* check_bat_ovp(). */
	if (s->temp >= 480 && s->mv > 4150)
		p->ovp = true;
	else if (p->ovp && !p->full &&
		 (s->temp < 470 || s->mv <= 4050))
		p->ovp = false;

	/* BQ hardware temperature protection from charger_check_status(). */
	p->cold = s->temp < (p->cold ? -80 : -100);
	p->hot = s->temp >= (p->hot ? 580 : 600);

	p->night_hold = s->night && s->soc >= (p->night_hold ? 76 : 80);

	/* handle_jeita_charge(): the temperature index and FCC target continue
	 * to update during OVP; only the JEITA FV vote is suppressed then.
	 * BAT_OVP_VOTER leaves at least age_cv as the effective FV floor.
	 */
	age_cv = l83_age_cv(s);
	p->band = l83_band(s->temp, p->band, initial);
	if (!p->ovp)
		p->cv = p->band == 6 ? 4100 : age_cv;
	else if (initial)
		p->cv = age_cv;
	else
		p->cv = l83_min(p->cv, age_cv);
	l83_jeita_descent(p, fcc[p->band]);

	/* select_charging_current_limit() plus thermal_limit_{dcp,qc2}. */
	switch (port) {
	case L83_PORT_HVDCP:
		base_input = s->qc11 ? 1400 : 2050;
		base_fcc = s->qc11 ? 2400 : 3600;
		thermal_fcc = qc[level];
		break;
	case L83_PORT_DCP:
		base_input = 2050;
		base_fcc = 3600;
		thermal_fcc = dcp[level];
		break;
	case L83_CDP:
		base_input = base_fcc = thermal_fcc = 1500;
		break;
	case L83_FLOAT:
	case L83_NONSTANDARD:
		base_input = base_fcc = thermal_fcc = 1000;
		break;
	default:
		base_input = 500;
		base_fcc = thermal_fcc = 512;
		break;
	}

	if (s->compatible) {
		/* The 0x0c second source is qualified only to these limits. */
		base_input = l83_min(base_input, 1500);
		base_fcc = l83_min(base_fcc, 1984);
	}
	p->input = base_input;
	target = l83_min(l83_min(3600, base_fcc), thermal_fcc);
	target = l83_min(target, p->jeita_fcc);
	if (p->night_hold)
		target = 0;
	p->fcc = target;
	p->initialized = true;

	return !p->cold && !p->hot && !p->ovp && !p->full &&
	       !p->night_hold;
}
#endif
