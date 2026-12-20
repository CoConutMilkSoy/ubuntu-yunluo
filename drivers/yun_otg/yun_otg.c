// SPDX-License-Identifier: GPL-2.0
/* Short-lived VBUS owner for a yunluo host session. */
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/regulator/consumer.h>
#include <linux/usb.h>
#include <linux/workqueue.h>

static struct regulator *vbus;
static bool sourcing;
module_param(sourcing, bool, 0444);
static DEFINE_MUTEX(supply_lock);

static void stop_supply(struct work_struct *work)
{
    mutex_lock(&supply_lock);
    if (sourcing) {
        if (regulator_disable(vbus))
            pr_err("yun_otg: failed to disable VBUS\n");
        else
            sourcing = false;
    }
    mutex_unlock(&supply_lock);
}

static DECLARE_DELAYED_WORK(timeout_work, stop_supply);

static int usb_event(struct notifier_block *nb, unsigned long event, void *data)
{
    struct usb_device *udev = data;

    if (event != USB_DEVICE_ADD && event != USB_DEVICE_REMOVE)
        return NOTIFY_DONE;
    /* Only the direct child of the physical port owns this session. */
    if (udev->parent != udev->bus->root_hub ||
        strcmp(dev_name(udev->bus->controller), "musb-hdrc"))
        return NOTIFY_DONE;

    cancel_delayed_work_sync(&timeout_work);
    if (event == USB_DEVICE_REMOVE)
        stop_supply(NULL);
    return NOTIFY_OK;
}

static struct notifier_block usb_nb = { .notifier_call = usb_event };

/* Recheck the hardware after the user-space debounce and cmode change.
 * Reading STATUS leaves the vendor driver's interrupt register intact.
 */
static int check_port(void)
{
    struct device *dev = bus_find_device_by_name(&i2c_bus_type, NULL, "0-0060");
    struct i2c_client *client;
    int ret = -ENODEV;

    if (!dev)
        return ret;
    client = i2c_verify_client(dev);
    if (client && !strcmp(client->name, "wusb3801") &&
        i2c_smbus_read_byte_data(client, 0x01) == 0x16) {
        ret = i2c_smbus_read_byte_data(client, 0x04);
        if (ret > 0)
            ret = -EBUSY;
    }
    put_device(dev);
    return ret;
}

static int __init yun_otg_init(void)
{
    int ret;

    vbus = regulator_get_optional(NULL, "usb-otg-vbus");
    if (IS_ERR(vbus))
        return PTR_ERR(vbus);

    ret = regulator_is_enabled(vbus);
    if (ret) {
        ret = ret < 0 ? ret : -EBUSY;
        goto put;
    }
    ret = regulator_set_voltage(vbus, 5000000, 5000000);
    if (ret)
        goto put;
    ret = regulator_set_current_limit(vbus, 1800000, 1800000);
    if (ret)
        goto put;

    usb_register_notify(&usb_nb);
    mutex_lock(&supply_lock);
    ret = check_port();
    if (!ret)
        ret = regulator_enable(vbus);
    if (!ret) {
        sourcing = true;
        schedule_delayed_work(&timeout_work, msecs_to_jiffies(5000));
    }
    mutex_unlock(&supply_lock);
    if (!ret)
        return 0;
    usb_unregister_notify(&usb_nb);
put:
    regulator_put(vbus);
    return ret;
}

static void __exit yun_otg_exit(void)
{
    usb_unregister_notify(&usb_nb);
    cancel_delayed_work_sync(&timeout_work);
    stop_supply(NULL);
    regulator_put(vbus);
}

module_init(yun_otg_init);
module_exit(yun_otg_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Redmi Pad supervised USB host supply");
