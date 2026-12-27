/* SPDX-License-Identifier: GPL-2.0-only */
/* WUSB3801 rev 0x16: an unpowered sink can leave STAT at zero and
 * produce a burst on TEST00 each time the DRP controller advertises Rp.
 * Preserve the L83 confirmation window. A candidate is never authority
 * to turn on boost: the regulator independently checks CC and VBUS.
 */
#ifndef L83_PORT_H
#define L83_PORT_H

#define L83_DRP_MODE		0x24
#define L83_DRP_PULSE		0x72
#define L83_DRP_INTERVAL_MS	50
#define L83_DRP_WINDOW_MS	850
#define L83_DRP_SETTLE_MS	80
#define L83_DRP_PULSES		4
#define L83_USB_WAIT_MS		5000
#define L83_QUIET_MS		2000
#define L83_RETRY_MS		30000

struct l83_drp {
	unsigned long long first, next;
	unsigned int pulses;
	bool gap;
};

enum l83_scan {
	L83_IDLE,
	L83_CONFIRM,
	L83_SETTLE,
	L83_REQUEST,
};

static inline enum l83_scan l83_observe(struct l83_drp *drp, unsigned long long now,
					int mode, int status, int test, int external)
{
	if (mode != L83_DRP_MODE || status || test < 0 || external) {
		drp->pulses = 0;
		return L83_IDLE;
	}
	if (drp->pulses == L83_DRP_PULSES) {
		if (now < drp->next)
			return L83_SETTLE;
		drp->pulses = 0;
		return now < drp->next + L83_DRP_INTERVAL_MS ? L83_REQUEST : L83_IDLE;
	}
	if (drp->pulses && now - drp->first >= L83_DRP_WINDOW_MS)
		drp->pulses = 0;
	if (test != L83_DRP_PULSE) {
		drp->gap = true;
		return drp->pulses ? L83_CONFIRM : L83_IDLE;
	}
	if (drp->pulses && (now < drp->next || !drp->gap))
		return L83_CONFIRM;
	drp->gap = false;
	if (!drp->pulses)
		drp->first = now;
	if (++drp->pulses == L83_DRP_PULSES) {
		drp->next = now + L83_DRP_SETTLE_MS;
		return L83_SETTLE;
	}
	drp->next = now + L83_DRP_INTERVAL_MS;
	return L83_CONFIRM;
}

static inline bool l83_cc_sink(int cc)
{
	/* Rd at CC1 or CC2, no source current or VBUS detected. */
	return cc == 0x05 || cc == 0x06;
}

static inline bool l83_boost_safe(int id, int mode, int cc, int control, int status, int vbus)
{
	return id == 0x16 && mode == L83_DRP_MODE && (!cc || l83_cc_sink(cc)) &&
	       control >= 0 && status >= 0 &&
	       vbus >= 0 && !(control & 0x20) && !(status & 0xe4) && !(vbus & 0x80);
}

#endif
