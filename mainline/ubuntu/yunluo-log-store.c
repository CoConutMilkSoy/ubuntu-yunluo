// SPDX-License-Identifier: GPL-2.0-only
/* Keep the preloader's view of the printk ring current across a warm reset. */
#include <linux/init.h>
#include <linux/kmsg_dump.h>
#include <linux/mfd/syscon.h>
#include <linux/of.h>
#include <linux/printk.h>
#include <linux/reboot.h>
#include <linux/regmap.h>
#include <asm/cacheflush.h>

static void yunluo_flush_printk(struct kmsg_dumper *dumper,
			       struct kmsg_dump_detail *detail)
{
	unsigned long start = (unsigned long)log_buf_addr_get();

	/* The next preloader reads DRAM with the CPU caches off. In particular,
	 * the last messages immediately before RESTART2 can still be dirty.
	 */
	dcache_clean_poc(start, start + log_buf_len_get());
}

static struct kmsg_dumper yunluo_dumper = {
	.dump = yunluo_flush_printk,
	.max_reason = KMSG_DUMP_SHUTDOWN,
};

static int __init yunluo_log_store_init(void)
{
	if (!of_machine_is_compatible("xiaomi,yunluo"))
		return 0;

	return kmsg_dump_register(&yunluo_dumper);
}
arch_initcall(yunluo_log_store_init);

static struct regmap *reboot_regmap;

/* An intentional normal reboot of a working development system should
 * boot it again. Keep the fallback on panic, watchdog and explicit
 * bootloader resets. Preserve every bit outside the validated mode field.
 */
static int yunluo_normal_restart(struct notifier_block *nb, unsigned long action, void *cmd)
{
	if (action == SYS_RESTART && (!cmd || !*(char *)cmd || !strcmp(cmd, "normal")))
		regmap_update_bits(reboot_regmap, 0x24, 0xf, 0);
	return NOTIFY_DONE;
}

static struct notifier_block yunluo_restart_nb = {
	.notifier_call = yunluo_normal_restart,
};

/*
 * Arm the same one-shot NONRST_REG2 field as syscon-reboot-mode before probing built-in
 * peripheral drivers. A watchdog or panic can then return to Fastboot if it
 * bypasses the usual reboot notifiers. No flash or RTC state is touched.
 */
static int __init yunluo_arm_test_return(void)
{
	struct device_node *wdt, *mode;
	struct regmap *map;
	u32 off, mask, value, check;
	int ret = -EINVAL;

	if (!of_machine_is_compatible("xiaomi,yunluo") ||
	    of_property_read_bool(of_chosen, "xiaomi,persistent-root"))
		return 0;

	wdt = of_find_compatible_node(NULL, NULL, "mediatek,mt6789-wdt");
	if (!wdt)
		return -ENODEV;
	mode = of_get_child_by_name(wdt, "reboot-mode");
	if (!mode || !of_device_is_compatible(mode, "syscon-reboot-mode") ||
	    of_property_read_u32(mode, "offset", &off) || off != 0x24 ||
	    of_property_read_u32(mode, "mask", &mask) || mask != 0xf ||
	    of_property_read_u32(mode, "mode-bootloader", &value) || value != 3)
		goto out;
	map = syscon_node_to_regmap(wdt);
	if (IS_ERR(map)) {
		ret = PTR_ERR(map);
		goto out;
	}
	ret = regmap_update_bits(map, off, mask, value);
	if (!ret)
		ret = regmap_read(map, off, &check);
	if (!ret && (check & mask) != value)
		ret = -EIO;
	if (!ret) {
		reboot_regmap = map;
		ret = register_reboot_notifier(&yunluo_restart_nb);
	}
	if (!ret)
		pr_notice("yunluo: armed Fastboot return for this test\n");
out:
	of_node_put(mode);
	of_node_put(wdt);
	if (ret)
		pr_warn("yunluo: cannot arm test return (%d)\n", ret);
	return ret;
}
arch_initcall(yunluo_arm_test_return);
