/* SPDX-License-Identifier: GPL-2.0-only */
/* MT6789 L83 production bin. Reference: gpufreq_mt6789.c and yun_guard. */
#include <linux/io.h>
#include <linux/of.h>
#include <linux/power_supply.h>
#include <linux/thermal.h>

static int mt6789_gpu_bin(struct device *dev)
{
	static const u32 anchor_mhz[] = { 1100, 700, 390 };
	static const u32 anchor_uv[] = { 750000, 625000, 575000 };
	struct dev_pm_opp_config cfg = {};
	unsigned int mask = BIT(0);
	void __iomem *avs;
	int i;

	/* Only use the calibrated table on the same production segment with
	 * all three matching AVS points. Do not extrapolate to other chips. */
	if (of_property_read_bool(dev->of_node, "mediatek,mt6789-production")) {
		avs = devm_platform_ioremap_resource(to_platform_device(dev), 2);
		if (!IS_ERR(avs)) {
			for (i = 0; i < ARRAY_SIZE(anchor_mhz); i++) {
				u32 val = readl(avs + i * 4);

				if (((val >> 8) & 0x7ff) != anchor_mhz[i] ||
				    (val & 0xff) * 6250 != anchor_uv[i])
					break;
			}
			if (i == ARRAY_SIZE(anchor_mhz)) {
				cfg.prop_name = "l83";
				mask = BIT(1);
			}
		}
	}
	cfg.supported_hw = &mask;
	cfg.supported_hw_count = 1;
	dev_info(dev, "MT6789 GPU OPP profile: %s\n", cfg.prop_name ?: "fallback");
	return devm_pm_opp_set_config(dev, &cfg);
}

/* Follow the 5.10 temperature limits and hysteresis. Never boost before
 * all thermal zones and the battery gauge have produced valid samples. */
static bool mt6789_can_boost(struct panfrost_devfreq *df)
{
	static const char * const zones[] = {
		"cpu-little1", "cpu-little2", "cpu-little3", "cpu-little4",
		"cpu-big1", "cpu-big2", "cpu-big3", "cpu-big4",
		"gpu1", "gpu2", "soc1", "soc2", "md",
	};
	struct power_supply *bat;
	union power_supply_propval temp;
	int i, t, err;

	if (time_before(jiffies, df->next_check) && df->next_check)
		return !df->hot;
	df->next_check = jiffies + msecs_to_jiffies(250);
	for (i = 0; i < ARRAY_SIZE(zones); i++) {
		struct thermal_zone_device *tz = thermal_zone_get_zone_by_name(zones[i]);

		if (IS_ERR_OR_NULL(tz) || thermal_zone_get_temp(tz, &t) ||
		    t <= 0 || t >= (df->hot ? 60000 : 65000))
			goto throttle;
	}
	bat = power_supply_get_by_name("battery");
	if (!bat)
		goto throttle;
	err = power_supply_get_property(bat, POWER_SUPPLY_PROP_TEMP, &temp);
	power_supply_put(bat);
	if (err || temp.intval <= 0 || temp.intval >= (df->hot ? 380 : 400))
		goto throttle;
	df->hot = false;
	return true;
throttle:
	df->hot = true;
	return false;
}
