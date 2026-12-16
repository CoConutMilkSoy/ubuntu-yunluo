// SPDX-License-Identifier: GPL-2.0
#include <linux/module.h>
#include <linux/backlight.h>
#include <linux/of.h>
#include "leds.h"

static struct backlight_device *panel;
/* Do not cache the LED pointer: the provider may be unregistered. */
static int panel_led(int level, int *maximum)
{
 struct led_classdev *led;
 int result = -ENODEV;
 down_read(&leds_list_lock);
 list_for_each_entry(led, &leds_list, node) {
  if (strcmp(led->name, "lcd-backlight"))
   continue;
  mutex_lock(&led->led_access);
  if (maximum)
   *maximum = led->max_brightness;
  if (level < 0) {
   result = led_get_brightness(led);
  } else if (level > led->max_brightness || led_sysfs_is_disabled(led)) {
   result = -EINVAL;
  } else {
   led_set_brightness(led, level);
   flush_work(&led->set_brightness_work);
   result = 0;
  }
  mutex_unlock(&led->led_access);
  break;
 }
 up_read(&leds_list_lock);
 return result;
}
static int yun_update(struct backlight_device *bd)
{
 return panel_led(backlight_get_brightness(bd), NULL);
}
static int yun_get(struct backlight_device *bd)
{
 return panel_led(-1, NULL);
}
static const struct backlight_ops ops = {
 .update_status = yun_update,
 .get_brightness = yun_get,
};
static int __init yun_init(void)
{
 struct backlight_properties props = { .type = BACKLIGHT_PLATFORM };
 int current_level, limit = 0;
 if (!of_machine_is_compatible("mediatek,MT6789"))
  return -ENODEV;
 current_level = panel_led(-1, &limit);
 if (current_level < 0 || limit != 2047 || current_level > limit)
  return -ENODEV;
 props.max_brightness = limit;
 props.brightness = current_level;
 panel = backlight_device_register("yunluo-panel", NULL, NULL, &ops, &props);
 return PTR_ERR_OR_ZERO(panel);
}
static void __exit yun_exit(void)
{
 backlight_device_unregister(panel);
}
module_init(yun_init);
module_exit(yun_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Redmi Pad LED to Linux backlight class bridge");
