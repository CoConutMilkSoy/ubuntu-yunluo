/* SPDX-License-Identifier: GPL-2.0-only */
/* Protected BQ2589x VBUS regulator, owned by the Type-C port controller. */
#include <linux/regulator/driver.h>
#include "l83-port.h"

static int l83_write_mode(struct l83_usb *usb, u8 mode)
{
	int reg = i2c_smbus_read_byte_data(usb->client, 3);
	int ret;

	if (reg < 0)
		return reg;
	/* Do not replay the self-clearing watchdog reset bit. */
	ret = i2c_smbus_write_byte_data(usb->client, 3, (reg & ~0x70) | mode);
	if (ret)
		return ret;
	reg = i2c_smbus_read_byte_data(usb->client, 3);
	return reg < 0 ? reg : (reg & 0x30) == mode ? 0 : -EIO;
}

static int l83_idle(struct l83_usb *usb)
{
	int id, mode, cc, control, stat, vbus;

	lockdep_assert_held(&usb->lock);
	if (!l83_cc_ready(usb) || usb->source_attached || usb->muxed)
		return -EBUSY;
	id = i2c_smbus_read_byte_data(usb->cc, 1);
	mode = i2c_smbus_read_byte_data(usb->cc, 2);
	control = i2c_smbus_read_byte_data(usb->client, 3);
	stat = i2c_smbus_read_byte_data(usb->client, L83_BQ_REG_STATUS);
	vbus = i2c_smbus_read_byte_data(usb->client, L83_BQ_REG_VBUS_VOLTAGE);
	cc = i2c_smbus_read_byte_data(usb->cc, L83_WUSB_REG_STATUS);
	return l83_boost_safe(id, mode, cc, control, stat, vbus) ? 0 : -EBUSY;
}

static int l83_stop_locked(struct l83_usb *usb)
{
	int ret;

	lockdep_assert_held(&usb->lock);
	if (!usb->sourcing)
		return 0;
	ret = l83_write_mode(usb, usb->original_mode);
	if (ret) {
		dev_err_ratelimited(&usb->client->dev, "VBUS shutdown failed: %d\n", ret);
		return ret;
	}
	usb->sourcing = false;
	i2c_smbus_write_byte_data(usb->client, 0x0a, usb->original_boost);
	power_supply_changed(usb->psy);
	return 0;
}

static int l83_vbus_disable(struct regulator_dev *rdev)
{
	struct l83_usb *usb = rdev_get_drvdata(rdev);

	guard(mutex)(&usb->lock);
	return l83_stop_locked(usb);
}

static int l83_vbus_enabled(struct regulator_dev *rdev)
{
	struct l83_usb *usb = rdev_get_drvdata(rdev);
	int mode;

	guard(mutex)(&usb->lock);
	mode = i2c_smbus_read_byte_data(usb->client, 3);
	return mode < 0 ? mode : !!(mode & BIT(5));
}

static int l83_vbus_enable(struct regulator_dev *rdev)
{
	struct l83_usb *usb = rdev_get_drvdata(rdev);
	struct usb_role_switch *sw;
	int ret, mode, boost;

	sw = usb_role_switch_find_by_fwnode(of_fwnode_handle(usb->controller));
	if (!sw)
		return -ENODEV;
	ret = usb_role_switch_get_role(sw) == USB_ROLE_HOST ? 0 : -EBUSY;
	usb_role_switch_put(sw);
	if (ret)
		return ret;

	guard(mutex)(&usb->lock);
	if (usb->sourcing || usb->shutdown || usb->retry_stop)
		return -EBUSY;
	ret = l83_idle(usb);
	if (ret)
		return ret;
	mode = i2c_smbus_read_byte_data(usb->client, 3);
	boost = i2c_smbus_read_byte_data(usb->client, 0x0a);
	if (mode < 0 || boost < 0 || (mode & BIT(5)))
		return -EIO;
	usb->original_mode = mode & 0x30;
	usb->original_boost = boost;
	/* Xiaomi BQ2589X_BOOST_VOL_CURR, as in bq2589x_set_voltage_sel. */
	ret = i2c_smbus_write_byte_data(usb->client, 0x0a, 0x72);
	if (ret)
		return ret;
	if (i2c_smbus_read_byte_data(usb->client, 0x0a) != 0x72 || l83_idle(usb)) {
		i2c_smbus_write_byte_data(usb->client, 0x0a, boost);
		return -EBUSY;
	}
	usb->sourcing = true;
	ret = l83_write_mode(usb, 0x20);
	if (ret) {
		/* The write may have completed even if the readback failed.
		 * The consumer cannot release a failed enable, so retry here.
		 */
		if (l83_stop_locked(usb)) {
			usb->retry_stop = true;
			mod_delayed_work(system_percpu_wq, &usb->poll, msecs_to_jiffies(100));
		}
		return ret;
	}
	power_supply_changed(usb->psy);
	return 0;
}

static const struct regulator_ops l83_vbus_ops = {
	.enable = l83_vbus_enable,
	.disable = l83_vbus_disable,
	.is_enabled = l83_vbus_enabled,
};

static const struct regulator_desc l83_vbus_desc = {
	.name = "usb_otg_vbus",
	.of_match = "usb-otg-vbus",
	.type = REGULATOR_VOLTAGE,
	.ops = &l83_vbus_ops,
	.owner = THIS_MODULE,
	.n_voltages = 1,
	.fixed_uV = 4998000,
};

static void l83_shutdown(struct i2c_client *client)
{
	struct l83_usb *usb = i2c_get_clientdata(client);
	int i;

	disable_delayed_work_sync(&usb->poll);
	guard(mutex)(&usb->lock);
	usb->shutdown = true;
	for (i = 0; i < 3 && l83_stop_locked(usb); i++)
		usleep_range(5000, 6000);
}

static void l83_put_otg(void *data)
{
	struct l83_usb *usb = data;

	if (usb->cc)
		put_device(&usb->cc->dev);
	of_node_put(usb->cc_node);
	of_node_put(usb->controller);
}

static int l83_init_otg(struct l83_usb *usb)
{
	struct device *dev = &usb->client->dev;
	struct regulator_config cfg = { .dev = dev, .driver_data = usb };
	struct regulator_dev *rdev;
	int ret;

	usb->cc_node = of_parse_phandle(dev->of_node, "xiaomi,typec", 0);
	usb->controller = of_parse_phandle(dev->of_node, "xiaomi,musb", 0);
	ret = devm_add_action_or_reset(dev, l83_put_otg, usb);
	if (ret)
		return ret;
	if (!usb->cc_node || !usb->controller)
		return -EINVAL;
	rdev = devm_regulator_register(dev, &l83_vbus_desc, &cfg);
	return PTR_ERR_OR_ZERO(rdev);
}
