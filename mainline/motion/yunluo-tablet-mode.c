// SPDX-License-Identifier: GPL-2.0-only
/* Fixed slate posture on Xiaomi L83, independent of the motion sensor. */
#include <linux/init.h>
#include <linux/input.h>
#include <linux/of.h>

/*
 * There is no folding keyboard base. Report the permanent tablet posture
 * even with a wireless mouse attached, and even if the IMU is reprobed.
 */
static int __init yunluo_tablet_init(void)
{
	struct input_dev *tablet;
	int ret;

	if (!of_machine_is_compatible("xiaomi,yunluo") ||
	    !of_property_present(of_root, "chassis-type") ||
	    of_property_match_string(of_root, "chassis-type", "tablet") < 0)
		return 0;

	tablet = input_allocate_device();
	if (!tablet)
		return -ENOMEM;
	tablet->name = "yunluo-tablet-mode";
	tablet->phys = "yunluo-tablet-mode/input0";
	tablet->id.bustype = BUS_HOST;
	input_set_capability(tablet, EV_SW, SW_TABLET_MODE);
	input_report_switch(tablet, SW_TABLET_MODE, 1);
	ret = input_register_device(tablet);
	if (ret)
		input_free_device(tablet);
	return ret;
}
device_initcall(yunluo_tablet_init);
