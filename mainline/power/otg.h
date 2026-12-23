/* SPDX-License-Identifier: GPL-2.0-only */
/* Port of drivers/yun_otg/yun_otg.c and the 5.10 BQ2589x VBUS regulator.
 * Use the existing charger client and require independent WUSB and VBUS
 * checks. An unpowered port never causes a trial boost by itself. */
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
	int stat, vbus, mode;

	if (!usb->cc || !usb->cc->dev.driver)
		return -ENODEV;
	if (i2c_smbus_read_byte_data(usb->cc, 1) != 0x16 ||
	    i2c_smbus_read_byte_data(usb->cc, 2) != 0x24 ||
	    i2c_smbus_read_byte_data(usb->cc, 4) != 0)
		return -EBUSY;
	mode = i2c_smbus_read_byte_data(usb->client, 3);
	stat = i2c_smbus_read_byte_data(usb->client, 0x0b);
	vbus = i2c_smbus_read_byte_data(usb->client, 0x11);
	if (mode < 0 || stat < 0 || vbus < 0)
		return -EIO;
	if ((mode & BIT(5)) || (stat & 0xe4) || (vbus & BIT(7)))
		return -EBUSY;
	return 0;
}

static int l83_stop_locked(struct l83_usb *usb)
{
	int ret;

	if (!usb->sourcing)
		return 0;
	ret = l83_write_mode(usb, usb->original_mode);
	if (ret) {
		dev_err_ratelimited(&usb->client->dev, "VBUS shutdown failed: %d\n", ret);
		mod_delayed_work(system_percpu_wq, &usb->timeout, msecs_to_jiffies(100));
		return ret;
	}
	usb->sourcing = false;
	usb->attached = false;
	i2c_smbus_write_byte_data(usb->client, 0x0a, usb->original_boost);
	power_supply_changed(usb->psy);
	return 0;
}

static void l83_timeout(struct work_struct *work)
{
	struct l83_usb *usb = container_of(to_delayed_work(work), struct l83_usb, timeout);

	mutex_lock(&usb->lock);
	if (!usb->attached)
		l83_stop_locked(usb);
	mutex_unlock(&usb->lock);
}

static int l83_usb_event(struct notifier_block *nb, unsigned long event, void *data)
{
	struct usb_device *udev = data;
	struct l83_usb *usb = container_of(nb, struct l83_usb, nb);

	if (event != USB_DEVICE_ADD && event != USB_DEVICE_REMOVE)
		return NOTIFY_DONE;
	if (!udev->parent || udev->parent != udev->bus->root_hub ||
	    !udev->bus->controller->parent ||
	    udev->bus->controller->parent->of_node != usb->controller)
		return NOTIFY_DONE;
	mutex_lock(&usb->lock);
	if (usb->sourcing) {
		usb->attached = event == USB_DEVICE_ADD;
		if (!usb->attached)
			l83_stop_locked(usb);
	}
	mutex_unlock(&usb->lock);
	return NOTIFY_OK;
}

static ssize_t host_power_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct l83_usb *usb = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%u %u\n", READ_ONCE(usb->sourcing), READ_ONCE(usb->attached));
}

static ssize_t host_power_store(struct device *dev, struct device_attribute *attr,
				const char *buf, size_t count)
{
	struct l83_usb *usb = dev_get_drvdata(dev);
	struct usb_role_switch *sw;
	int ret, mode, boost;

	if (sysfs_streq(buf, "off")) {
		mutex_lock(&usb->lock);
		ret = l83_stop_locked(usb);
		mutex_unlock(&usb->lock);
		return ret ?: count;
	}
	if (!sysfs_streq(buf, "on") || !usb->controller)
		return -EINVAL;
	sw = usb_role_switch_find_by_fwnode(of_fwnode_handle(usb->controller));
	if (!sw)
		return -ENODEV;
	ret = usb_role_switch_get_role(sw) == USB_ROLE_HOST ? 0 : -EBUSY;
	usb_role_switch_put(sw);
	if (ret)
		return ret;
	mutex_lock(&usb->lock);
	if (usb->sourcing) {
		ret = -EBUSY;
		goto out;
	}
	ret = l83_idle(usb);
	if (ret)
		goto out;
	mode = i2c_smbus_read_byte_data(usb->client, 3);
	boost = i2c_smbus_read_byte_data(usb->client, 0x0a);
	if (mode < 0 || boost < 0 || (mode & BIT(5))) {
		ret = -EIO;
		goto out;
	}
	usb->original_mode = mode & 0x30;
	usb->original_boost = boost;
	/* Xiaomi BQ2589X_BOOST_VOL_CURR, as in bq2589x_set_voltage_sel. */
	ret = i2c_smbus_write_byte_data(usb->client, 0x0a, 0x72);
	if (ret)
		goto out;
	ret = l83_idle(usb);
	if (ret || i2c_smbus_read_byte_data(usb->client, 0x0a) != 0x72) {
		i2c_smbus_write_byte_data(usb->client, 0x0a, boost);
		ret = ret ?: -EIO;
		goto out;
	}
	usb->sourcing = true;
	usb->attached = false;
	ret = l83_write_mode(usb, 0x20);
	if (ret)
		l83_stop_locked(usb);
	else
		mod_delayed_work(system_percpu_wq, &usb->timeout, 5 * HZ);
out:
	mutex_unlock(&usb->lock);
	return ret ?: count;
}
static DEVICE_ATTR_RW(host_power);

static ssize_t port_idle_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct l83_usb *usb = dev_get_drvdata(dev);
	int ret;

	mutex_lock(&usb->lock);
	ret = !usb->sourcing && !l83_idle(usb);
	mutex_unlock(&usb->lock);
	return sysfs_emit(buf, "%d\n", ret);
}
static DEVICE_ATTR_RO(port_idle);

static void l83_shutdown(struct i2c_client *client)
{
	struct l83_usb *usb = i2c_get_clientdata(client);

	if (!usb)
		return;
	mutex_lock(&usb->lock);
	l83_stop_locked(usb);
	mutex_unlock(&usb->lock);
}

static void l83_stop_otg(void *data)
{
	struct l83_usb *usb = data;

	usb_unregister_notify(&usb->nb);
	l83_shutdown(usb->client);
	cancel_delayed_work_sync(&usb->timeout);
	if (usb->cc)
		put_device(&usb->cc->dev);
	of_node_put(usb->controller);
}

static int l83_init_otg(struct l83_usb *usb)
{
	struct device *dev = &usb->client->dev;
	struct device_node *np = of_parse_phandle(dev->of_node, "xiaomi,typec", 0);
	int ret;

	if (!np)
		return 0;
	usb->cc = of_find_i2c_device_by_node(np);
	of_node_put(np);
	if (!usb->cc)
		return -EPROBE_DEFER;
	usb->controller = of_parse_phandle(dev->of_node, "xiaomi,musb", 0);
	usb->nb.notifier_call = l83_usb_event;
	usb_register_notify(&usb->nb);
	ret = devm_add_action_or_reset(dev, l83_stop_otg, usb);
	if (ret)
		return ret;
	ret = device_create_file(dev, &dev_attr_port_idle);
	if (ret)
		return ret;
	ret = device_create_file(dev, &dev_attr_host_power);
	if (ret)
		device_remove_file(dev, &dev_attr_port_idle);
	return ret;
}
