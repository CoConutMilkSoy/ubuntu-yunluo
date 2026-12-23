// SPDX-License-Identifier: GPL-2.0-only
/* BQ25890 charging detection, protected OTG supply and status for Redmi Pad. */
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/phy/phy.h>
#include <linux/power_supply.h>
#include <linux/usb.h>
#include <linux/usb/role.h>
#include <linux/workqueue.h>

#define L83_BQ_REG_IINLIM	0x00
#define L83_BQ_REG_CONTROL0	0x02
#define L83_BQ_REG_STATUS	0x0b
#define L83_BQ_REG_VBUS_VOLTAGE	0x11
#define L83_BQ_REG_VREG		0x06

#define L83_BQ_HVDCP_EN		BIT(3)
#define L83_BQ_AUTO_DPDM	BIT(0)
#define L83_BQ_FORCE_DPDM	BIT(1)
#define L83_BQ_IINLIM_MASK	GENMASK(5, 0)

#define L83_WUSB_REG_STATUS	0x04
#define L83_WUSB_TYPE_MASK	GENMASK(4, 2)
#define L83_WUSB_TYPE_SRC	0x08
#define L83_WUSB_CURRENT_MASK	GENMASK(6, 5)
#define L83_WUSB_CURRENT_1P5	0x40
#define L83_WUSB_CURRENT_3P0	0x60

#define L83_PORT_HVDCP		4
#define L83_PORT_DCP		3
#define L83_MAX_DETECT_TRIES	3
#define L83_PHY_BC11_SET	1
#define L83_PHY_BC11_CLR	2

struct l83_usb {
	struct i2c_client *client;
	struct power_supply *psy;
	struct delayed_work poll;
	int last;
	struct i2c_client *cc;
	struct device_node *controller;
	struct notifier_block nb;
	struct mutex lock;
	struct delayed_work timeout;
	struct gpio_desc *switch_sel;
	struct phy *usb_phy;
	int detected_type;
	int detect_tries;
	bool source_attached;
	bool muxed;
	bool sourcing, attached;
	u8 original_mode, original_boost;
};

static enum power_supply_property const l83_props[] = {
	POWER_SUPPLY_PROP_ONLINE, POWER_SUPPLY_PROP_STATUS, POWER_SUPPLY_PROP_USB_TYPE,
	POWER_SUPPLY_PROP_VOLTAGE_NOW, POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE,
	POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,
};

static int l83_map_usb_type(int type)
{
	switch (type) {
	case 1:
		return POWER_SUPPLY_USB_TYPE_SDP;
	case 2:
		return POWER_SUPPLY_USB_TYPE_CDP;
	case L83_PORT_DCP:
	case 5:
	case 6:
		return POWER_SUPPLY_USB_TYPE_DCP;
	case L83_PORT_HVDCP:
		/* Matches the 5.10 charger classification. WUSB3801 has no
		 * PD BMC transceiver; BQ25890 negotiates the high-voltage
		 * D+/D- contract and 5.10 reports that mode as PD. */
		return POWER_SUPPLY_USB_TYPE_PD;
	default:
		return POWER_SUPPLY_USB_TYPE_UNKNOWN;
	}
}

static int l83_read(struct power_supply *psy, enum power_supply_property prop,
		    union power_supply_propval *val)
{
	struct l83_usb *usb = power_supply_get_drvdata(psy);
	int stat, type, reg;

	stat = i2c_smbus_read_byte_data(usb->client, L83_BQ_REG_STATUS);
	if (stat < 0)
		return stat;
	type = READ_ONCE(usb->detected_type);
	if (type < 0)
		type = FIELD_GET(GENMASK(7, 5), stat);
	switch (prop) {
	case POWER_SUPPLY_PROP_ONLINE:
		val->intval = READ_ONCE(usb->source_attached) ||
			      (type != 7 && !!(stat & BIT(2)));
		break;
	case POWER_SUPPLY_PROP_STATUS:
		switch (FIELD_GET(GENMASK(4, 3), stat)) {
		case 0:
			val->intval = POWER_SUPPLY_STATUS_NOT_CHARGING;
			break;
		case 3:
			val->intval = POWER_SUPPLY_STATUS_FULL;
			break;
		default:
			val->intval = POWER_SUPPLY_STATUS_CHARGING;
		}
		break;
	case POWER_SUPPLY_PROP_USB_TYPE:
		val->intval = l83_map_usb_type(type);
		break;
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		reg = i2c_smbus_read_byte_data(usb->client, L83_BQ_REG_VBUS_VOLTAGE);
		if (reg < 0)
			return reg;
		if (!(reg & BIT(7)))
			return -ENODATA;
		val->intval = 2600000 + (reg & 127) * 100000;
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE:
		reg = i2c_smbus_read_byte_data(usb->client, L83_BQ_REG_VREG);
		if (reg < 0)
			return reg;
		val->intval = 3840000 + (reg >> 2) * 16000;
		break;
	case POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT:
		reg = i2c_smbus_read_byte_data(usb->client, L83_BQ_REG_IINLIM);
		if (reg < 0)
			return reg;
		val->intval = 100000 + (reg & L83_BQ_IINLIM_MASK) * 50000;
		break;
	default:
		return -EINVAL;
	}
	return 0;
}

static const struct power_supply_desc l83_desc = {
	.name = "usb",
	.type = POWER_SUPPLY_TYPE_USB,
	.properties = l83_props,
	.num_properties = ARRAY_SIZE(l83_props),
	.get_property = l83_read,
	.usb_types = BIT(POWER_SUPPLY_USB_TYPE_UNKNOWN) |
		     BIT(POWER_SUPPLY_USB_TYPE_SDP) |
		     BIT(POWER_SUPPLY_USB_TYPE_CDP) |
		     BIT(POWER_SUPPLY_USB_TYPE_DCP) |
		     BIT(POWER_SUPPLY_USB_TYPE_PD),
};

static int l83_set_iinlim(struct l83_usb *usb, unsigned int ma)
{
	int reg, value;

	if (ma < 100)
		ma = 100;
	else if (ma > 3250)
		ma = 3250;
	value = (ma - 100) / 50;
	reg = i2c_smbus_read_byte_data(usb->client, L83_BQ_REG_IINLIM);
	if (reg < 0)
		return reg;
	reg = (reg & ~L83_BQ_IINLIM_MASK) | value;
	return i2c_smbus_write_byte_data(usb->client, L83_BQ_REG_IINLIM, reg);
}

static int l83_route_charger(struct l83_usb *usb, bool charger)
{
	int ret = 0;

	if (charger) {
		if (usb->usb_phy) {
			ret = phy_set_mode_ext(usb->usb_phy, PHY_MODE_USB_DEVICE,
					       L83_PHY_BC11_SET);
			if (ret)
				return ret;
		}
		if (usb->switch_sel)
			gpiod_set_value_cansleep(usb->switch_sel, 1);
	} else {
		if (usb->switch_sel)
			gpiod_set_value_cansleep(usb->switch_sel, 0);
		if (usb->usb_phy)
			ret = phy_set_mode_ext(usb->usb_phy, PHY_MODE_USB_DEVICE,
					       L83_PHY_BC11_CLR);
	}
	if (!ret)
		usb->muxed = charger;
	return ret;
}

static int l83_restart_device_session(struct l83_usb *usb)
{
	int ret;

	if (!usb->usb_phy)
		return 0;
	/* Returning D+/D- is not enough after the charger sampled the bus:
	 * end the stale MUSB session and let the device PHY present again. */
	ret = phy_set_mode(usb->usb_phy, PHY_MODE_INVALID);
	if (ret)
		return ret;
	usleep_range(1000, 2000);
	return phy_set_mode(usb->usb_phy, PHY_MODE_USB_DEVICE);
}

static unsigned int l83_cc_iinlim(u8 wusb_status)
{
	u8 cc_current = wusb_status & L83_WUSB_CURRENT_MASK;

	if (cc_current == L83_WUSB_CURRENT_3P0 || cc_current == L83_WUSB_CURRENT_1P5)
		return 1500;
	return 500;
}

static int l83_detect_charger(struct l83_usb *usb, u8 wusb_status)
{
	int reg, stat, ret, type, i;

	ret = l83_route_charger(usb, true);
	if (ret)
		return ret;
	ret = l83_set_iinlim(usb, 500);
	if (ret)
		goto restore;
	reg = i2c_smbus_read_byte_data(usb->client, L83_BQ_REG_CONTROL0);
	if (reg < 0) {
		ret = reg;
		goto restore;
	}
	/* WUSB3801 has no PD physical layer. Match the 5.10 board flow:
	 * route D+/D- to BQ25890, enable HVDCP and request one detection. */
	reg &= ~L83_BQ_FORCE_DPDM;
	reg |= L83_BQ_HVDCP_EN | L83_BQ_AUTO_DPDM;
	ret = i2c_smbus_write_byte_data(usb->client, L83_BQ_REG_CONTROL0, reg);
	if (ret)
		goto restore;
	ret = i2c_smbus_write_byte_data(usb->client, L83_BQ_REG_CONTROL0,
					reg | L83_BQ_FORCE_DPDM);
	if (ret)
		goto restore;
	/* BC1.2 initially reports DCP; the BQ25890 upgrades to HVDCP about
	 * two seconds after FORCE_DPDM on this board. Wait for that transition
	 * before deciding whether D+/D- can be returned to the USB PHY. */
	for (i = 0; i < 36; i++) {
		msleep(100);
		stat = i2c_smbus_read_byte_data(usb->client, L83_BQ_REG_STATUS);
		if (stat < 0) {
			ret = stat;
			goto restore;
		}
		type = FIELD_GET(GENMASK(7, 5), stat);
		if (type == L83_PORT_HVDCP || type == 1 || type == 2)
			break;
	}
	usb->last = stat;
	if (type == L83_PORT_HVDCP) {
		l83_set_iinlim(usb, 1500);
		usb->detected_type = type;
		return 0;
	}
	ret = l83_route_charger(usb, false);
	if (ret)
		return ret;
	l83_restart_device_session(usb);
	switch (type) {
	case 1:
		l83_set_iinlim(usb, 500);
		break;
	case 2:
	case L83_PORT_DCP:
		l83_set_iinlim(usb, 1500);
		break;
	default:
		l83_set_iinlim(usb, l83_cc_iinlim(wusb_status));
		break;
	}
	if (type >= 1 && type <= L83_PORT_DCP)
		usb->detected_type = type;
	return 0;

restore:
	l83_route_charger(usb, false);
	return ret;
}

static void l83_charge_poll_locked(struct l83_usb *usb)
{
	int wusb, ret;
	bool attached;

	if (usb->sourcing)
		return;
	if (!usb->cc)
		return;
	wusb = i2c_smbus_read_byte_data(usb->cc, L83_WUSB_REG_STATUS);
	if (wusb < 0)
		return;
	attached = (wusb & L83_WUSB_TYPE_MASK) == L83_WUSB_TYPE_SRC;
	if (!attached) {
		if (usb->source_attached || usb->detected_type >= 0 || usb->muxed) {
			l83_route_charger(usb, false);
			l83_set_iinlim(usb, 500);
			usb->source_attached = false;
			usb->detected_type = -1;
			usb->detect_tries = 0;
			power_supply_changed(usb->psy);
		}
		return;
	}
	if (!usb->source_attached) {
		usb->source_attached = true;
		usb->detected_type = -1;
		usb->detect_tries = 0;
	}
	if (usb->detected_type >= 0)
		return;
	if (usb->detect_tries >= L83_MAX_DETECT_TRIES) {
		l83_route_charger(usb, false);
		l83_set_iinlim(usb, l83_cc_iinlim(wusb));
		usb->detected_type = L83_PORT_DCP;
		power_supply_changed(usb->psy);
		return;
	}
	usb->detect_tries++;
	ret = l83_detect_charger(usb, wusb);
	if (!ret && usb->detected_type >= 0)
		power_supply_changed(usb->psy);
}

static void l83_poll(struct work_struct *work)
{
	struct l83_usb *usb = container_of(to_delayed_work(work), struct l83_usb, poll);
	int stat, old_type;

	mutex_lock(&usb->lock);
	old_type = usb->detected_type;
	l83_charge_poll_locked(usb);
	stat = i2c_smbus_read_byte_data(usb->client, L83_BQ_REG_STATUS);
	if (stat >= 0 && (usb->last != stat || old_type != usb->detected_type)) {
		usb->last = stat;
		power_supply_changed(usb->psy);
	}
	mutex_unlock(&usb->lock);
	queue_delayed_work(system_freezable_wq, &usb->poll, HZ / 2);
}

#include "otg.h"

static int l83_init_charging(struct l83_usb *usb)
{
	struct device *dev = &usb->client->dev;
	int ret;

	usb->detected_type = -1;
	usb->switch_sel = devm_gpiod_get_optional(dev, "switch-sel", GPIOD_OUT_LOW);
	if (IS_ERR(usb->switch_sel))
		return dev_err_probe(dev, PTR_ERR(usb->switch_sel),
				     "Failed to get DPDM switch GPIO\n");
	usb->usb_phy = devm_phy_optional_get(dev, "usb2-phy");
	if (IS_ERR(usb->usb_phy))
		return dev_err_probe(dev, PTR_ERR(usb->usb_phy),
				     "Failed to get USB2 PHY\n");
	if (!usb->usb_phy)
		return 0;
	ret = phy_set_mode_ext(usb->usb_phy, PHY_MODE_USB_DEVICE, L83_PHY_BC11_CLR);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to route DPDM to USB\n");
	return 0;
}

static int l83_probe(struct i2c_client *client)
{
	static char *consumers[] = { "battery" };
	struct power_supply_config cfg = {
		.supplied_to = consumers, .num_supplicants = ARRAY_SIZE(consumers),
	};
	struct l83_usb *usb;
	int id = i2c_smbus_read_byte_data(client, 0x14);

	if (id < 0)
		return id;
	/* This L83 also ships with a register-compatible 0x0c variant. */
	if (client->addr != 0x6a || ((id & 0x38) != 0x18 && id != 0x0c))
		return dev_err_probe(&client->dev, -ENODEV, "Unexpected charger ID %#x\n", id);
	usb = devm_kzalloc(&client->dev, sizeof(*usb), GFP_KERNEL);
	if (!usb)
		return -ENOMEM;
	usb->client = client;
	usb->detected_type = -1;
	mutex_init(&usb->lock);
	INIT_DELAYED_WORK(&usb->timeout, l83_timeout);
	usb->last = -1;
	cfg.drv_data = usb;
	usb->psy = devm_power_supply_register(&client->dev, &l83_desc, &cfg);
	if (IS_ERR(usb->psy))
		return PTR_ERR(usb->psy);
	INIT_DELAYED_WORK(&usb->poll, l83_poll);
	i2c_set_clientdata(client, usb);
	id = l83_init_charging(usb);
	if (id)
		return id;
	id = l83_init_otg(usb);
	if (id)
		return id;
	queue_delayed_work(system_freezable_wq, &usb->poll, HZ / 5);
	return 0;
}

static void l83_remove(struct i2c_client *client)
{
	struct l83_usb *usb = i2c_get_clientdata(client);

	cancel_delayed_work_sync(&usb->poll);
	mutex_lock(&usb->lock);
	l83_route_charger(usb, false);
	mutex_unlock(&usb->lock);
	device_remove_file(&client->dev, &dev_attr_host_power);
	device_remove_file(&client->dev, &dev_attr_port_idle);
}

static const struct of_device_id l83_match[] = {
	{ .compatible = "xiaomi,yunluo-bq25890-monitor" }, {}
};
MODULE_DEVICE_TABLE(of, l83_match);
static struct i2c_driver l83_driver = {
	.driver = { .name = "yunluo-usb-power", .of_match_table = l83_match },
	.probe = l83_probe, .remove = l83_remove, .shutdown = l83_shutdown,
};
module_i2c_driver(l83_driver);
MODULE_DESCRIPTION("BQ25890 charging, status and protected OTG supply for Redmi Pad");
MODULE_LICENSE("GPL");
