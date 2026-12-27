/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * L83 unpowered adapters often leave STAT at zero. Sample only that case
 * and hand non-zero status back to the normal WUSB3801 Type-C reporting.
 * The work item is the only owner of the VBUS reference and MUSB role.
 */
#include <linux/backlight.h>
#include <linux/delay.h>
#include <linux/of_graph.h>
#include <linux/power_supply.h>
#include <linux/usb.h>
#include <linux/usb/role.h>
#include "l83-port.h"

static bool yunluo_otg = true;
module_param(yunluo_otg, bool, 0644);
MODULE_PARM_DESC(yunluo_otg, "Allow automatic accessory detection on the Redmi Pad");

enum l83_link { L83_DEVICE, L83_WAIT, L83_ATTACHED, L83_REMOVED };

struct l83_port {
	struct wusb3801 *chip;
	struct usb_role_switch *role;
	struct device_node *controller;
	struct power_supply *supply;
	struct backlight_device *backlight;
	struct delayed_work work;
	struct notifier_block notifier;
	atomic_t link;
	unsigned long deadline, retry;
	bool stopping;
};

static int l83_usb_notify(struct notifier_block *nb, unsigned long event, void *data)
{
	struct l83_port *port = container_of(nb, struct l83_port, notifier);
	struct usb_device *udev = data;

	if (event != USB_DEVICE_ADD && event != USB_DEVICE_REMOVE)
		return NOTIFY_DONE;
	/* Only a direct child of this MUSB root hub owns the connection.
	 * Removing a mouse behind the hub must not power down its siblings.
	 */
	if (!udev->parent || udev->parent != udev->bus->root_hub ||
	    !udev->bus->controller->parent ||
	    udev->bus->controller->parent->of_node != port->controller)
		return NOTIFY_DONE;
	if (event == USB_DEVICE_ADD)
		atomic_cmpxchg(&port->link, L83_WAIT, L83_ATTACHED);
	else if (atomic_cmpxchg(&port->link, L83_ATTACHED, L83_REMOVED) == L83_ATTACHED)
		mod_delayed_work(system_freezable_wq, &port->work, 0);
	return NOTIFY_OK;
}

static int l83_sample(struct l83_port *port, struct l83_drp *drp)
{
	struct regmap *map = port->chip->regmap;
	unsigned int mode, status, test;
	union power_supply_propval v = {};
	int ret;

	if (!READ_ONCE(yunluo_otg) || READ_ONCE(port->stopping))
		return L83_IDLE;
	ret = regmap_read(map, WUSB3801_REG_TEST00, &test);
	if (ret || (!drp->pulses && test != L83_DRP_PULSE))
		return L83_IDLE;
	ret = regmap_read(map, WUSB3801_REG_STAT, &status);
	if (ret || status)
		return L83_IDLE;
	ret = regmap_read(map, WUSB3801_REG_CTRL0, &mode);
	if (ret || mode != L83_DRP_MODE)
		return L83_IDLE;
	if (test == L83_DRP_PULSE || drp->pulses == L83_DRP_PULSES) {
		ret = power_supply_get_property(port->supply, POWER_SUPPLY_PROP_PRESENT, &v);
		if (ret)
			return L83_IDLE;
	}
	return l83_observe(drp, ktime_to_ms(ktime_get_boottime()), mode, status, test, v.intval);
}

static bool l83_accessory(struct l83_port *port)
{
	struct l83_drp drp = {};
	unsigned long end = jiffies + msecs_to_jiffies(L83_DRP_WINDOW_MS + L83_DRP_SETTLE_MS);

	do {
		switch (l83_sample(port, &drp)) {
		case L83_REQUEST:
			return true;
		case L83_SETTLE:
			msleep(L83_DRP_SETTLE_MS);
			break;
		case L83_CONFIRM:
			if (!drp.gap)
				usleep_range(3000, 4000);
			else
				usleep_range(1000, 1500);
			break;
		default:
			return false;
		}
	} while (time_before(jiffies, end));
	return false;
}

static int l83_restore_device(struct l83_port *port)
{
	struct wusb3801 *chip = port->chip;
	int ret;

	if (chip->vbus_on) {
		ret = regulator_disable(chip->vbus_supply);
		if (ret)
			return ret;
		chip->vbus_on = false;
	}
	atomic_set(&port->link, L83_DEVICE);
	if (usb_role_switch_get_role(port->role) != USB_ROLE_DEVICE) {
		ret = usb_role_switch_set_role(port->role, USB_ROLE_NONE);
		if (ret)
			return ret;
		msleep(500);
		ret = usb_role_switch_set_role(port->role, USB_ROLE_DEVICE);
		if (ret)
			return ret;
	}
	wusb3801_report(chip, 0);
	return 0;
}

static int l83_start_host(struct l83_port *port, unsigned int status)
{
	struct wusb3801 *chip = port->chip;
	union power_supply_propval v;
	unsigned int cc;
	int ret;

	/* A real Rd indication is also supported on adapters for which the
	 * chip completes attachment without the board-specific pulse path.
	 */
	if (status)
		msleep(L83_DRP_SETTLE_MS);
	if (!READ_ONCE(yunluo_otg) || READ_ONCE(port->stopping))
		return -ECANCELED;
	if (regmap_read(chip->regmap, WUSB3801_REG_STAT, &cc) || cc != status ||
	    power_supply_get_property(port->supply, POWER_SUPPLY_PROP_PRESENT, &v) ||
	    v.intval)
		return -EAGAIN;
	if (regulator_is_enabled(chip->vbus_supply) != 0)
		return -EBUSY;
	ret = usb_role_switch_set_role(port->role, USB_ROLE_HOST);
	if (ret)
		return ret;
	atomic_set(&port->link, L83_WAIT);
	/* The charger checks chip revision, CC, power-good and external VBUS
	 * again immediately before programming boost.
	 */
	ret = regulator_enable(chip->vbus_supply);
	if (ret)
		return ret;
	chip->vbus_on = true;
	port->deadline = jiffies + msecs_to_jiffies(L83_USB_WAIT_MS);
	msleep(100);
	if (atomic_read(&port->link) == L83_WAIT) {
		ret = usb_role_switch_set_role(port->role, USB_ROLE_HOST);
		if (ret && ret != -EBUSY)
			return ret;
	}
	wusb3801_report(chip, status ?: WUSB3801_STAT_PARTNER_SNK);
	return 0;
}

static void l83_port_work(struct work_struct *work)
{
	struct l83_port *port = container_of(to_delayed_work(work), struct l83_port, work);
	struct wusb3801 *chip = port->chip;
	unsigned int status;
	unsigned int delay = 250;
	int ret, link;

	if (READ_ONCE(port->stopping))
		return;
	ret = regmap_read(chip->regmap, WUSB3801_REG_STAT, &status);
	if (chip->vbus_on) {
		link = atomic_read(&port->link);
		if (ret || link == L83_REMOVED ||
		    usb_role_switch_get_role(port->role) != USB_ROLE_HOST ||
		    !READ_ONCE(yunluo_otg) ||
		    (link == L83_WAIT && time_after_eq(jiffies, port->deadline)) ||
		    (status & WUSB3801_STAT_PARTNER) == WUSB3801_STAT_PARTNER_SRC ||
		    regulator_is_enabled(chip->vbus_supply) != 1) {
			port->retry = jiffies + msecs_to_jiffies(link == L83_REMOVED ?
						  L83_QUIET_MS : L83_RETRY_MS);
			goto restore;
		}
		delay = 150;
		goto out;
	}
	if (usb_role_switch_get_role(port->role) != USB_ROLE_DEVICE)
		goto restore;
	if (ret)
		goto out;
	/* Never report sourcing on a raw CC indication before authorisation. */
	if ((status & WUSB3801_STAT_PARTNER) == WUSB3801_STAT_PARTNER_SNK)
		wusb3801_report(chip, 0);
	else
		wusb3801_report(chip, status);
	if ((status && !l83_cc_sink(status)) || !READ_ONCE(yunluo_otg) ||
	    time_before(jiffies, port->retry))
		goto out;
	if (!status && !l83_accessory(port)) {
		delay = port->backlight && backlight_is_blank(port->backlight) ? 97 : 8;
		goto out;
	}
	ret = l83_start_host(port, status);
	if (!ret) {
		delay = 100;
		goto out;
	}
	if (ret == -EAGAIN)
		goto out;
	dev_warn_ratelimited(chip->dev, "OTG request refused: %d\n", ret);
	port->retry = jiffies + msecs_to_jiffies(ret == -EBUSY ? 500 : L83_RETRY_MS);
restore:
	ret = l83_restore_device(port);
	if (ret) {
		dev_err_ratelimited(chip->dev, "failed to restore peripheral role: %d\n", ret);
		delay = 100;
	} else {
		delay = 0;
	}
out:
	if (!READ_ONCE(port->stopping))
		queue_delayed_work(system_freezable_wq, &port->work, msecs_to_jiffies(delay));
}

static void l83_put_port(void *data)
{
	struct l83_port *port = data;

	usb_role_switch_put(port->role);
	of_node_put(port->controller);
	if (port->backlight)
		put_device(&port->backlight->dev);
}

static int l83_setup(struct wusb3801 *chip, struct fwnode_handle *connector)
{
	struct device *dev = chip->dev;
	struct device_node *node = to_of_node(connector);
	struct l83_port *port;
	unsigned int id;
	int ret;

	ret = regmap_read(chip->regmap, WUSB3801_REG_DEVICE_ID, &id);
	if (ret || id != 0x16)
		return dev_err_probe(dev, ret ?: -ENODEV, "unexpected WUSB3801 revision\n");
	port = devm_kzalloc_obj(dev, *port);
	if (!port)
		return -ENOMEM;
	port->chip = chip;
	chip->l83 = port;
	port->supply = devm_power_supply_get_by_reference(dev, "power-supplies");
	if (IS_ERR_OR_NULL(port->supply))
		return dev_err_probe(dev, port->supply ? PTR_ERR(port->supply) : -EPROBE_DEFER,
				     "charger not ready\n");
	chip->vbus_supply = devm_of_regulator_get_optional(dev, node, "vbus");
	if (IS_ERR(chip->vbus_supply))
		return dev_err_probe(dev, PTR_ERR(chip->vbus_supply), "missing VBUS regulator\n");
	port->role = fwnode_usb_role_switch_get(connector);
	if (IS_ERR_OR_NULL(port->role))
		return dev_err_probe(dev, port->role ? PTR_ERR(port->role) : -EPROBE_DEFER,
				     "missing USB role switch\n");
	port->controller = of_graph_get_remote_node(node, 0, 0);
	port->backlight = backlight_device_get_by_name("yunluo-panel");
	ret = devm_add_action_or_reset(dev, l83_put_port, port);
	if (ret)
		return ret;
	if (!port->controller)
		return -EINVAL;
	if (chip->port_type != TYPEC_PORT_DRP || chip->cap.prefer_role != TYPEC_SINK ||
	    chip->pwr_opmode != TYPEC_PWR_MODE_USB)
		return -EINVAL;
	port->notifier.notifier_call = l83_usb_notify;
	INIT_DELAYED_WORK(&port->work, l83_port_work);
	atomic_set(&port->link, L83_DEVICE);
	port->retry = jiffies;
	/* Same two quirk registers as the L83 Android probe. */
	ret = regmap_write(chip->regmap, WUSB3801_REG_TEST02, 0);
	if (ret)
		return ret;
	return regmap_write(chip->regmap, WUSB3801_REG_TEST09, 0);
}

static void l83_quiesce(struct l83_port *port)
{
	int i;

	if (!port || READ_ONCE(port->stopping))
		return;
	WRITE_ONCE(port->stopping, true);
	usb_unregister_notify(&port->notifier);
	disable_delayed_work_sync(&port->work);
	for (i = 0; i < 3 && l83_restore_device(port); ++i)
		msleep(100);
}
