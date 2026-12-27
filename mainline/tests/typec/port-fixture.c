// SPDX-License-Identifier: GPL-2.0-only
/* QEMU-only I2C registers and a USB role switch. No physical bus access. */
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/usb/role.h>

enum cable { EMPTY, HUB, EXTERNAL, CHARGER, BUS_ERROR, COMPUTER, STUCK, CROSSOVER, RD };
static unsigned int cable, boosts, sessions;
static unsigned int role = USB_ROLE_DEVICE;
module_param(cable, uint, 0644);
module_param(boosts, uint, 0444);
module_param(sessions, uint, 0444);
module_param(role, uint, 0444);

static u8 cc_regs[32] = { [1] = 0x16 };
static u8 bq_regs[32] = { [3] = 0x1a, [0x14] = 0x0c };

static int port_xfer(struct i2c_adapter *adapter, u16 addr, unsigned short flags, char dir,
		     u8 reg, int size, union i2c_smbus_data *data)
{
	unsigned int attached = READ_ONCE(cable);
	bool power = attached == EXTERNAL || attached == CHARGER || attached == COMPUTER;
	u8 *regs;

	if ((addr != 0x60 && addr != 0x6a) || reg >= ARRAY_SIZE(cc_regs) ||
	    size != I2C_SMBUS_BYTE_DATA)
		return -EINVAL;
	regs = addr == 0x60 ? cc_regs : bq_regs;
	if (dir == I2C_SMBUS_WRITE) {
		if (addr == 0x6a && reg == 3 && (data->byte & BIT(5)))
			boosts++;
		regs[reg] = data->byte;
		return 0;
	}
	data->byte = regs[reg];
	if (addr == 0x60) {
		if (reg == 4) {
			if (attached == BUS_ERROR)
				return -EIO;
			if (attached == CHARGER)
				data->byte = 0xea;
			if (attached == COMPUTER)
				data->byte = 0xc9;
			if (attached == RD)
				data->byte = 0x06;
		}
		if (reg == 6) {
			bool pulse = ktime_to_ms(ktime_get_boottime()) % 85 < 16;

			data->byte = (attached == STUCK || (attached != EMPTY && pulse)) ?
				     0x72 : 0xb2;
		}
	} else if (reg == 0x0b) {
		data->byte = power && attached != EXTERNAL ? 0x24 : 0;
	} else if (reg == 0x11) {
		data->byte = power ? 0x98 : 0;
	}
	return 0;
}

static u32 port_functionality(struct i2c_adapter *adapter)
{
	return I2C_FUNC_SMBUS_BYTE_DATA;
}

static const struct i2c_algorithm port_algo = {
	.smbus_xfer = port_xfer,
	.functionality = port_functionality,
};

static int port_set(struct usb_role_switch *sw, enum usb_role value)
{
	if (value == USB_ROLE_HOST) {
		sessions++;
		if (READ_ONCE(cable) == CROSSOVER)
			WRITE_ONCE(cable, COMPUTER);
	}
	WRITE_ONCE(role, value);
	return 0;
}

static enum usb_role port_get(struct usb_role_switch *sw)
{
	return READ_ONCE(role);
}

static void unregister_role(void *sw)
{
	usb_role_switch_unregister(sw);
}

static int port_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct usb_role_switch_desc desc = {
		.fwnode = dev_fwnode(dev), .get = port_get, .set = port_set,
		.allow_userspace_control = true,
	};
	struct usb_role_switch *sw;
	struct i2c_adapter *bus;
	int ret;

	if (!of_machine_is_compatible("linux,dummy-virt"))
		return -ENODEV;
	bus = devm_kzalloc_obj(dev, *bus);
	if (!bus)
		return -ENOMEM;
	sw = usb_role_switch_register(dev, &desc);
	if (IS_ERR(sw))
		return PTR_ERR(sw);
	ret = devm_add_action_or_reset(dev, unregister_role, sw);
	if (ret)
		return ret;
	bus->owner = THIS_MODULE;
	bus->dev.parent = dev;
	device_set_node(&bus->dev, dev_fwnode(dev));
	bus->algo = &port_algo;
	strscpy(bus->name, "QEMU L83 cable fixture");
	return devm_i2c_add_adapter(dev, bus);
}

static const struct of_device_id port_match[] = {
	{ .compatible = "test,yunluo-port" },
	{}
};

static struct platform_driver port_driver = {
	.driver = { .name = "yunluo-port-test", .of_match_table = port_match },
	.probe = port_probe,
};
module_platform_driver(port_driver);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("QEMU-only WUSB3801 and BQ2589x bus fixture");
