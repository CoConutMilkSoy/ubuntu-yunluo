// SPDX-License-Identifier: GPL-2.0-only
/* L83 WUSB3801. Never read the clear-on-read interrupt register. */
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>

static ssize_t port_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct i2c_client *c = to_i2c_client(dev);
	int mode = i2c_smbus_read_byte_data(c, 2);
	int status = i2c_smbus_read_byte_data(c, 4);
	int cc = i2c_smbus_read_byte_data(c, 6);

	if (mode < 0 || status < 0 || cc < 0)
		return -EIO;
	return sysfs_emit(buf, "%02x %02x %02x\n", mode, status, cc);
}
static DEVICE_ATTR_RO(port);

static int l83_typec_probe(struct i2c_client *c)
{
	int ret;

	if (!of_machine_is_compatible("xiaomi,yunluo") || c->addr != 0x60)
		return -ENODEV;
	ret = i2c_smbus_read_byte_data(c, 1);
	if (ret != 0x16)
		return dev_err_probe(&c->dev, ret < 0 ? ret : -ENODEV,
				     "Unexpected WUSB3801 revision %#x\n", ret);
	/* Same initialization as the Xiaomi tcpc_wusb3801 probe. */
	ret = i2c_smbus_write_byte_data(c, 8, 0);
	if (!ret)
		ret = i2c_smbus_write_byte_data(c, 0xf, 0);
	if (!ret)
		ret = i2c_smbus_write_byte_data(c, 2, 0x24);
	if (ret)
		return ret;
	return device_create_file(&c->dev, &dev_attr_port);
}

static void l83_typec_remove(struct i2c_client *c)
{
	device_remove_file(&c->dev, &dev_attr_port);
}

static const struct of_device_id l83_typec_of[] = {
	{ .compatible = "will,wusb3801" }, {}
};
MODULE_DEVICE_TABLE(of, l83_typec_of);

static struct i2c_driver l83_typec = {
	.driver = { .name = "yunluo-typec", .of_match_table = l83_typec_of },
	.probe = l83_typec_probe, .remove = l83_typec_remove,
};
module_i2c_driver(l83_typec);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Redmi Pad WUSB3801 accessory sensing");
