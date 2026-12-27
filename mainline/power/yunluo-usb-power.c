// SPDX-License-Identifier: GPL-2.0-only
/* BQ25890 charging detection, protected OTG supply and status for Redmi Pad. */
#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/phy/phy.h>
#include <linux/pm_wakeup.h>
#include <linux/power_supply.h>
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
#define L83_SOURCE_MASK		(BIT(7) | L83_WUSB_TYPE_MASK)
#define L83_SOURCE_PRESENT	(BIT(7) | L83_WUSB_TYPE_SRC)
#define L83_WUSB_CURRENT_MASK	GENMASK(6, 5)
#define L83_WUSB_CURRENT_1P5	0x40
#define L83_WUSB_CURRENT_3P0	0x60

#include "l83-policy.h"
#define L83_MAX_DETECT_TRIES	3
#define L83_PHY_BC11_SET	1
#define L83_PHY_BC11_CLR	2

struct l83_usb {
	struct i2c_client *client;
	struct power_supply *psy;
	char *consumer;
	struct delayed_work poll;
	int last;
	struct i2c_client *cc;
	struct device_node *cc_node;
	struct device_node *controller;
	struct mutex lock;
	struct mutex adc_lock;
	struct gpio_desc *switch_sel;
	struct phy *usb_phy;
	struct wakeup_source *charger_wake;
	int detected_type;
	int detect_tries;
	struct l83_policy policy;
	unsigned long next_sample, detached_at, retry_at;
	bool night, history_known, compatible, inhibited, qc11;
	bool source_attached;
	bool muxed;
	bool sourcing, retry_stop, shutdown;
	bool awake;
	u8 original_mode, original_boost;
};

static int l83_read_vbus(struct l83_usb *usb, int *mv);

/* The CC bus is a consumer of the BQ VBUS regulator. Register the
 * regulator first so fw_devlink can probe the *other* I2C controller.
 * Only resolve the optional live client while holding the policy lock.
 */
static bool l83_cc_ready(struct l83_usb *usb)
{
	lockdep_assert_held(&usb->lock);
	if (usb->cc && !device_is_registered(&usb->cc->dev)) {
		put_device(&usb->cc->dev);
		usb->cc = NULL;
	}
	if (!usb->cc)
		usb->cc = of_find_i2c_device_by_node(usb->cc_node);
	return usb->cc && READ_ONCE(usb->cc->dev.driver);
}

static const enum power_supply_property l83_props[] = {
	POWER_SUPPLY_PROP_PRESENT,
	POWER_SUPPLY_PROP_ONLINE, POWER_SUPPLY_PROP_STATUS, POWER_SUPPLY_PROP_USB_TYPE,
	POWER_SUPPLY_PROP_VOLTAGE_NOW, POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE,
	POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT, POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT,
	POWER_SUPPLY_PROP_CHARGE_TYPE, POWER_SUPPLY_PROP_CHARGE_TERM_CURRENT,
	POWER_SUPPLY_PROP_CHARGE_CONTROL_END_THRESHOLD,
	POWER_SUPPLY_PROP_CHARGE_CONTROL_START_THRESHOLD,
};

static int l83_map_usb_type(int type)
{
	switch (type) {
	case 1:
		return POWER_SUPPLY_USB_TYPE_SDP;
	case 2:
		return POWER_SUPPLY_USB_TYPE_CDP;
	case L83_PORT_DCP:
	case L83_FLOAT:
	case L83_NONSTANDARD:
		return POWER_SUPPLY_USB_TYPE_DCP;
	case L83_PORT_HVDCP:
		/* Five-pin 5.10 maps the BQ25890 D+/D- high-voltage result to
		 * POWER_SUPPLY_USB_TYPE_PD. WUSB3801 has no PD BMC transceiver;
		 * the "protocol" attribute reports the physical hvdcp mode.
		 */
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
	type = FIELD_GET(GENMASK(7, 5), stat);
	switch (prop) {
	case POWER_SUPPLY_PROP_PRESENT:
		reg = i2c_smbus_read_byte_data(usb->client, L83_BQ_REG_VBUS_VOLTAGE);
		if (reg < 0)
			return reg;
		val->intval = type != L83_OTG && ((stat & 0xe4) || (reg & BIT(7)));
		break;
	case POWER_SUPPLY_PROP_ONLINE:
		val->intval = type != L83_OTG && !!(stat & BIT(2));
		break;
	case POWER_SUPPLY_PROP_STATUS:
		if (READ_ONCE(usb->policy.full) && (stat & BIT(2)) && type != L83_OTG) {
			val->intval = POWER_SUPPLY_STATUS_FULL;
			break;
		}
		if (type == L83_OTG)
			val->intval = POWER_SUPPLY_STATUS_DISCHARGING;
		else if (!(stat & BIT(2)))
			val->intval = POWER_SUPPLY_STATUS_NOT_CHARGING;
		else if (FIELD_GET(GENMASK(4, 3), stat) == 3)
			val->intval = POWER_SUPPLY_STATUS_FULL;
		else
			/* bq2589x_get_charge_stat() maps idle with PG to charging. */
			val->intval = POWER_SUPPLY_STATUS_CHARGING;
		break;
	case POWER_SUPPLY_PROP_USB_TYPE:
		val->intval = l83_map_usb_type(type);
		break;
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		if (l83_read_vbus(usb, &reg))
			return -ENODATA;
		val->intval = reg * 1000;
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE:
		reg = i2c_smbus_read_byte_data(usb->client, L83_BQ_REG_VREG);
		if (reg < 0)
			return reg;
		val->intval = 3840000 + (reg >> 2) * 16000;
		break;
	case POWER_SUPPLY_PROP_CHARGE_CONTROL_END_THRESHOLD:
		val->intval = READ_ONCE(usb->night) ? 80 : 100;
		break;
	case POWER_SUPPLY_PROP_CHARGE_CONTROL_START_THRESHOLD:
		if (!READ_ONCE(usb->night))
			return -ENODATA;
		val->intval = 75;
		break;
	case POWER_SUPPLY_PROP_CHARGE_TYPE:
		if (!(stat & BIT(2)) || type == L83_OTG)
			val->intval = POWER_SUPPLY_CHARGE_TYPE_NONE;
		else if (type == L83_PORT_HVDCP)
			val->intval = POWER_SUPPLY_CHARGE_TYPE_FAST;
		else
			val->intval = POWER_SUPPLY_CHARGE_TYPE_STANDARD;
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT:
		reg = i2c_smbus_read_byte_data(usb->client, 4);
		if (reg < 0)
			return reg;
		val->intval = (reg & 127) * 64000;
		break;
	case POWER_SUPPLY_PROP_CHARGE_TERM_CURRENT:
		reg = i2c_smbus_read_byte_data(usb->client, 5);
		if (reg < 0)
			return reg;
		val->intval = ((reg & 15) + 1) * 64000;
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

static int l83_writable(struct power_supply *psy, enum power_supply_property prop)
{
	return prop == POWER_SUPPLY_PROP_CHARGE_CONTROL_END_THRESHOLD;
}

static int l83_set(struct power_supply *psy, enum power_supply_property prop,
		   const union power_supply_propval *val)
{
	struct l83_usb *usb = power_supply_get_drvdata(psy);

	if (!l83_writable(psy, prop) || (val->intval != 80 && val->intval != 100))
		return -EINVAL;
	mutex_lock(&usb->lock);
	usb->night = val->intval == 80;
	mutex_unlock(&usb->lock);
	power_supply_changed(psy);
	return 0;
}

static const struct power_supply_desc l83_desc = {
	.name = "usb",
	.type = POWER_SUPPLY_TYPE_USB,
	.properties = l83_props,
	.num_properties = ARRAY_SIZE(l83_props),
	.get_property = l83_read,
	.set_property = l83_set,
	.property_is_writeable = l83_writable,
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

static void l83_set_awake(struct l83_usb *usb, bool awake)
{
	if (!usb->charger_wake || usb->awake == awake)
		return;
	if (awake)
		__pm_stay_awake(usb->charger_wake);
	else
		__pm_relax(usb->charger_wake);
	usb->awake = awake;
}

static int l83_restart_device_session(struct l83_usb *usb)
{
	int ret;

	if (!usb->usb_phy)
		return 0;
	/* End the stale MUSB session after the charger sampled D+/D-.
	 * The peripheral PHY can now advertise the gadget again.
	 */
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

#include "charge.h"

static int l83_detect_charger(struct l83_usb *usb)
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
	/* WUSB3801 has no PD physical layer. The 5.10 board routes D+/D-
	 * to the BQ25890 and requests HVDCP with MAXC and ICO off.
	 */
	reg &= ~(BIT(7) | BIT(4) | BIT(2) | L83_BQ_FORCE_DPDM);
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
	 * before deciding whether D+/D- can be returned to the USB PHY.
	 */
	for (i = 0; i < 36; i++) {
		msleep(100);
		reg = i2c_smbus_read_byte_data(usb->cc, L83_WUSB_REG_STATUS);
		if (reg < 0 || (reg & L83_SOURCE_MASK) != L83_SOURCE_PRESENT) {
			ret = -ENOLINK;
			goto restore;
		}
		stat = i2c_smbus_read_byte_data(usb->client, L83_BQ_REG_STATUS);
		if (stat < 0) {
			ret = stat;
			goto restore;
		}
		type = FIELD_GET(GENMASK(7, 5), stat);
		if (type == L83_PORT_HVDCP || type == L83_SDP || type == L83_CDP)
			break;
	}
	if (type == L83_CDP) {
		/* 5.10 uses absolute 4.7 V VINDPM for a charging host. */
		ret = l83_update(usb, 0x0d, 0xff, BIT(7) | 21);
		if (ret)
			goto restore;
	}
	if (type != L83_PORT_HVDCP) {
		ret = l83_route_charger(usb, false);
		if (!ret)
			ret = l83_restart_device_session(usb);
		if (ret)
			return ret;
	}
	/* The IC can overwrite IINLIM during BC1.2. Reapply a safe limit
	 * until the next validated battery sample selects the profile.
	 */
	ret = l83_set_iinlim(usb, 500);
	if (ret)
		goto restore;
	usb->detected_type = type;
	return 0;

restore:
	l83_route_charger(usb, false);
	return ret;
}

static void l83_charge_poll_locked(struct l83_usb *usb)
{
	int wusb, limit, ret;

	if (usb->sourcing || !l83_cc_ready(usb))
		return;
	wusb = i2c_smbus_read_byte_data(usb->cc, L83_WUSB_REG_STATUS);
	if (wusb < 0)
		return;
	if ((wusb & L83_SOURCE_MASK) != L83_SOURCE_PRESENT) {
		if (usb->source_attached || usb->muxed) {
			l83_route_charger(usb, false);
			l83_set_iinlim(usb, 500);
			if (usb->detected_type == L83_CDP)
				l83_update(usb, 0x0d, BIT(7), 0);
			usb->source_attached = false;
			usb->detected_type = -1;
			usb->detached_at = jiffies;
			usb->policy = (struct l83_policy){};
			power_supply_changed(usb->psy);
		}
		l83_set_awake(usb, false);
		return;
	}
	/* Keep the temperature/full-charge supervisor running while external
	 * power is attached, matching the 5.10 charger wakelock.
	 */
	l83_set_awake(usb, true);
	if (!usb->source_attached) {
		usb->source_attached = true;
		usb->qc11 = usb->detached_at && time_before_eq(jiffies, usb->detached_at + HZ);
		usb->detect_tries = 0;
		usb->retry_at = jiffies;
	}
	/* Xiaomi rechecks DCP, floating and nonstandard results at 2 s intervals. */
	switch (usb->detected_type) {
	case L83_PORT_DCP:
		limit = 4;
		break;
	case L83_FLOAT:
		limit = 11;
		break;
	case L83_NONSTANDARD:
		limit = 6;
		break;
	case -1:
	case L83_NONE:
		limit = L83_MAX_DETECT_TRIES;
		break;
	default:
		return;
	}
	if (usb->detect_tries >= limit || time_before(jiffies, usb->retry_at))
		return;
	/* Let the charger negotiate only after the previous cycle is safe. */
	if (l83_inhibit(usb))
		return;
	usb->next_sample = jiffies;
	ret = l83_detect_charger(usb);
	if (ret == -ENOLINK) {
		/* CC debounce can drop PRESENT briefly while an adapter changes.
		 * Do not consume a finite retry budget for that transient.
		 */
		usb->retry_at = jiffies + HZ / 2;
	} else {
		usb->detect_tries++;
		usb->retry_at = jiffies + 2 * HZ;
	}
	if (ret && ret != -ENOLINK)
		dev_warn_ratelimited(&usb->client->dev, "DPDM detection failed: %d\n", ret);
}

#include "otg.h"

static void l83_poll(struct work_struct *work)
{
	struct l83_usb *usb = container_of(to_delayed_work(work), struct l83_usb, poll);
	int stat, old_type;

	mutex_lock(&usb->lock);
	if (usb->retry_stop && !l83_stop_locked(usb))
		usb->retry_stop = false;
	old_type = usb->detected_type;
	l83_charge_poll_locked(usb);
	stat = i2c_smbus_read_byte_data(usb->client, L83_BQ_REG_STATUS);
	l83_monitor(usb, stat);
	if (stat >= 0 && (usb->last != stat || old_type != usb->detected_type)) {
		usb->last = stat;
		power_supply_changed(usb->psy);
	}
	mutex_unlock(&usb->lock);
	queue_delayed_work(system_percpu_wq, &usb->poll, HZ / 2);
}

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

static ssize_t history_known_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct l83_usb *usb = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%u\n", READ_ONCE(usb->history_known));
}

static ssize_t history_known_store(struct device *dev, struct device_attribute *attr,
				   const char *buf, size_t count)
{
	struct l83_usb *usb = dev_get_drvdata(dev);
	bool known;

	if (kstrtobool(buf, &known))
		return -EINVAL;
	mutex_lock(&usb->lock);
	usb->history_known = known;
	mutex_unlock(&usb->lock);
	return count;
}
static DEVICE_ATTR_RW(history_known);

static ssize_t protocol_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	static const char * const names[] = {
		[L83_NONE] = "none", [L83_SDP] = "sdp", [L83_CDP] = "cdp",
		[L83_PORT_DCP] = "dcp", [L83_PORT_HVDCP] = "hvdcp",
		[L83_FLOAT] = "float", [L83_NONSTANDARD] = "nonstandard",
		[L83_OTG] = "otg",
	};
	struct l83_usb *usb = dev_get_drvdata(dev);
	int stat, type;

	type = READ_ONCE(usb->detected_type);
	if (type < 0) {
		mutex_lock(&usb->lock);
		stat = i2c_smbus_read_byte_data(usb->client, L83_BQ_REG_STATUS);
		mutex_unlock(&usb->lock);
		if (stat < 0)
			return stat;
		type = FIELD_GET(GENMASK(7, 5), stat);
	}
	return sysfs_emit(buf, "%s\n", names[type]);
}
static DEVICE_ATTR_RO(protocol);

static ssize_t registers_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct l83_usb *usb = dev_get_drvdata(dev);
	int reg, len = 0;

	mutex_lock(&usb->lock);
	for (reg = 0; reg <= 0x14; reg++) {
		int val = i2c_smbus_read_byte_data(usb->client, reg);

		if (val < 0) {
			len = val;
			break;
		}
		len += sysfs_emit_at(buf, len, "%02x=%02x\n", reg, val);
	}
	mutex_unlock(&usb->lock);
	return len;
}
static DEVICE_ATTR_RO(registers);

static struct attribute *l83_attrs[] = {
	&dev_attr_history_known.attr,
	&dev_attr_protocol.attr,
	&dev_attr_registers.attr,
	NULL,
};
static const struct attribute_group l83_group = { .attrs = l83_attrs };

static int l83_probe(struct i2c_client *client)
{
	struct power_supply_config cfg = {};
	struct l83_usb *usb;
	int id = i2c_smbus_read_byte_data(client, 0x14);

	if (id < 0)
		return id;
	/* This L83 also ships with a register-compatible 0x0c variant. */
	if (client->addr != 0x6a || ((id & 0x38) != 0x18 && id != 0x0c))
		return dev_err_probe(&client->dev, -ENODEV, "Unexpected charger ID %#x\n", id);
	usb = devm_kzalloc_obj(&client->dev, *usb);
	if (!usb)
		return -ENOMEM;
	usb->consumer = "battery";
	cfg.supplied_to = &usb->consumer;
	cfg.num_supplicants = 1;
	usb->client = client;
	usb->compatible = id == 0x0c;
	usb->next_sample = jiffies;
	usb->detected_type = -1;
	mutex_init(&usb->lock);
	mutex_init(&usb->adc_lock);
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
	id = l83_init_registers(usb);
	if (id)
		return dev_err_probe(&client->dev, id, "Failed to initialise BQ25890\n");
	usb->charger_wake = wakeup_source_register(&client->dev, "yunluo-charger");
	id = devm_device_add_group(&client->dev, &l83_group);
	if (id) {
		wakeup_source_unregister(usb->charger_wake);
		return id;
	}
	id = l83_init_otg(usb);
	if (id) {
		wakeup_source_unregister(usb->charger_wake);
		return id;
	}
	queue_delayed_work(system_percpu_wq, &usb->poll, HZ / 5);
	return 0;
}

static void l83_remove(struct i2c_client *client)
{
	struct l83_usb *usb = i2c_get_clientdata(client);

	l83_shutdown(client);
	mutex_lock(&usb->lock);
	l83_set_awake(usb, false);
	l83_route_charger(usb, false);
	mutex_unlock(&usb->lock);
	wakeup_source_unregister(usb->charger_wake);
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
