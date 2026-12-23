/* SPDX-License-Identifier: GPL-2.0-only */
/* MT6789 V5 manual RC calibration, MediaTek soc_temp_lvts.c. */
static int mt6789_lvts_measure(struct lvts_ctrl *ctrl, u32 rc_ref)
{
	void __iomem *base = ctrl->base;
	const u32 manual[] = { 0xc1030e00 };
	const u32 finish[] = { 0xc1030d10, 0xc10306b8 };
	u32 status, rc;
	int i, ret;

	if (!rc_ref)
		rc_ref = 2750;
	lvts_write_config(ctrl, manual, ARRAY_SIZE(manual));
	lvts_for_each_valid_sensor(i, ctrl) {
		const u32 measure[] = {
			0xc1030d00 | i, 0xc10306f8, 0xc1030500, 0xc1030420, 0xc1030302,
		};

		lvts_write_config(ctrl, measure, ARRAY_SIZE(measure));
		udelay(50);
		ret = readl_poll_timeout(LVTS_CONFIG(base), status,
					 !(status & BIT(25)), 2, 200);
		if (ret)
			return ret;
		writel(0xc1020000, LVTS_CONFIG(base));
		udelay(5);
		ret = readl_poll_timeout(LVTS_CONFIG(base), status,
					 !(status & BIT(24)), 2, 200);
		if (ret)
			return ret;
		rc = readl(base + 0xb0) & GENMASK(23, 0);
		if (!rc || (u64)max(rc, rc_ref) * 1000 > (u64)min(rc, rc_ref) * 1061)
			rc = rc_ref;

		ctrl->calibration[i] = ((u64)ctrl->calibration[i] * rc) >> 14;
		if (!ctrl->calibration[i] || ctrl->calibration[i] > GENMASK(20, 0))
			return -ERANGE;
	}
	lvts_write_config(ctrl, finish, ARRAY_SIZE(finish));
	return 0;
}
