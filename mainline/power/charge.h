/* SPDX-License-Identifier: GPL-2.0-only */
/* BQ25890 charging policy and register programming. All charger writes are
 * serialized with the OTG path by usb->lock.
 */
static int l83_update(struct l83_usb *usb, u8 reg, u8 mask, u8 value)
{
	int old, ret;

	old = i2c_smbus_read_byte_data(usb->client, reg);
	if (old < 0)
		return old;
	if ((old & mask) == (value & mask))
		return 0;
	ret = i2c_smbus_write_byte_data(usb->client, reg, (old & ~mask) | (value & mask));
	if (ret)
		return ret;
	ret = i2c_smbus_read_byte_data(usb->client, reg);
	if (ret < 0)
		return ret;
	return (ret & mask) == (value & mask) ? 0 : -EIO;
}

/* bq2589x_init_device() and bq2589x_parse_dt() defaults used by Android. */
static int l83_init_registers(struct l83_usb *usb)
{
	int ret;

	/* HIZ off, ENILIM off, input current held at 500 mA until detection. */
	ret = l83_update(usb, 0x00, 0xff, 8);
	if (ret)
		return ret;
	/* One-shot ADC, ICO off, HVDCP on, MAXC off, auto/force DPDM. */
	ret = l83_update(usb, 0x02, BIT(6) | BIT(4) | BIT(2) | BIT(1) | BIT(0),
			 BIT(3) | BIT(0));
	if (ret)
		return ret;
	/* Safe 512 mA ceiling before the first battery sample is available. */
	ret = l83_update(usb, 0x04, 0x7f, 8);
	if (ret)
		return ret;
	/* Precharge 128 mA (vendor default 180 mA truncates to code 1),
	 * hardware termination 448 mA (DTS ti,bq2589x,termination-current).
	 */
	ret = l83_update(usb, 0x05, 0xff, 0x16);
	if (ret)
		return ret;
	/* Conservative 4.416 V, 100 mV recharge threshold until age is known. */
	ret = l83_update(usb, 0x06, 0xfd, 36 << 2);
	if (ret)
		return ret;
	/* Termination on, watchdog off; preserve the factory safety timer. */
	ret = l83_update(usb, 0x07, BIT(7) | GENMASK(5, 4), BIT(7));
	if (ret)
		return ret;
	/* BAT_COMP 40 mOhm, VCLAMP 64 mV (bq2589x_set_ir_compensation). */
	ret = l83_update(usb, 0x08, 0xfc, 0x48);
	if (ret)
		return ret;
	/* 5.0 V boost and the vendor's 1.3 A default; OTG still selects its
	 * separately qualified 0x72 setting while sourcing.
	 */
	return l83_update(usb, 0x0a, 0xf7, 0x73);
}

static int l83_inhibit(struct l83_usb *usb)
{
	int mode = i2c_smbus_read_byte_data(usb->client, 3);
	int ret;

	if (mode < 0)
		return mode;
	if (mode & BIT(5))
		return -EBUSY;
	if (!(mode & BIT(4)))
		return 0;
	ret = l83_update(usb, 3, GENMASK(6, 4), 0);
	if (!ret)
		usb->inhibited = true;
	return ret;
}

static int l83_read_vbus(struct l83_usb *usb, int *mv)
{
	int control, reg, ret;

	mutex_lock(&usb->adc_lock);
	control = i2c_smbus_read_byte_data(usb->client, L83_BQ_REG_CONTROL0);
	if (control < 0) {
		ret = control;
		goto out;
	}
	if (!(control & BIT(7))) {
		ret = i2c_smbus_write_byte_data(usb->client,
						L83_BQ_REG_CONTROL0,
						control | BIT(7));
		if (ret)
			goto out;
	}
	usleep_range(15000, 20000);
	reg = i2c_smbus_read_byte_data(usb->client, L83_BQ_REG_VBUS_VOLTAGE);
	if (reg < 0) {
		ret = reg;
	} else if (!(reg & BIT(7))) {
		ret = -ENODATA;
	} else {
		*mv = 2600 + (reg & 127) * 100;
		ret = 0;
	}
out:
	mutex_unlock(&usb->adc_lock);
	return ret;
}

static bool l83_battery_sample(struct l83_sample *s)
{
	struct power_supply *bat = power_supply_get_by_name("battery");
	union power_supply_propval v;
	bool valid = false;

	if (!bat)
		return false;
	if (power_supply_get_property(bat, POWER_SUPPLY_PROP_PRESENT, &v) || !v.intval)
		goto out;
	if (power_supply_get_property(bat, POWER_SUPPLY_PROP_TEMP, &v))
		goto out;
	s->temp = v.intval;
	if (power_supply_get_property(bat, POWER_SUPPLY_PROP_VOLTAGE_NOW, &v))
		goto out;
	s->mv = v.intval / 1000;
	if (power_supply_get_property(bat, POWER_SUPPLY_PROP_CURRENT_NOW, &v))
		goto out;
	s->ma = v.intval / 1000;
	if (power_supply_get_property(bat, POWER_SUPPLY_PROP_CAPACITY, &v))
		goto out;
	s->soc = v.intval;
	if (power_supply_get_property(bat, POWER_SUPPLY_PROP_CHARGE_CONTROL_LIMIT, &v))
		goto out;
	s->level = v.intval;
	if (power_supply_get_property(bat, POWER_SUPPLY_PROP_CYCLE_COUNT, &v))
		goto out;
	s->cycles = v.intval;
	valid = true;
out:
	power_supply_put(bat);
	return valid;
}

static int l83_program(struct l83_usb *usb, const struct l83_sample *s)
{
	struct l83_policy *p = &usb->policy;
	int ret, reg;

	/* VREG and VRECHG. Preserve BATLOWV, safety timer and NTC protection. */
	reg = ((p->cv - 3840) / 16) << 2;
	if (s->temp <= 100)
		reg |= BIT(0);
	ret = l83_update(usb, 6, 0xfd, reg);
	if (ret)
		return ret;
	/* Factory termination is 448 mA. Precharge was fixed by l83_init_registers. */
	ret = l83_update(usb, 5, 0x0f, 6);
	if (ret)
		return ret;
	ret = l83_update(usb, 4, 0x7f, p->fcc / 64);
	if (ret)
		return ret;
	ret = l83_update(usb, 0, 0x3f, (p->input - 100) / 50);
	if (ret || !usb->inhibited)
		return ret;

	/* Never override a hardware fault, HIZ, an external disable or OTG. */
	reg = i2c_smbus_read_byte_data(usb->client, 0);
	if (reg < 0 || (reg & BIT(7)))
		return reg < 0 ? reg : -EBUSY;
	reg = i2c_smbus_read_byte_data(usb->client, 3);
	if (reg < 0 || (reg & BIT(5)))
		return reg < 0 ? reg : -EBUSY;
	ret = l83_update(usb, 3, GENMASK(6, 4), BIT(4));
	if (!ret)
		usb->inhibited = false;
	return ret;
}

static void l83_monitor(struct l83_usb *usb, int stat)
{
	struct l83_sample sample = {
		.known_cycles = usb->history_known,
		.night = usb->night,
		.qc11 = usb->qc11,
		.compatible = usb->compatible,
	};
	int type, vbus, fault, ret, cc;
	bool full = usb->policy.full;

	if (usb->sourcing)
		return;
	if (stat < 0)
		goto stop;
	if (!(stat & BIT(2)))
		return;
	if (!usb->source_attached || usb->detected_type < 0 || !l83_cc_ready(usb))
		goto stop;
	if (time_before(jiffies, usb->next_sample))
		return;
	usb->next_sample = jiffies + HZ;
	type = FIELD_GET(GENMASK(7, 5), stat);
	if (type == L83_OTG)
		return;
	if (l83_read_vbus(usb, &vbus))
		goto stop;
	fault = i2c_smbus_read_byte_data(usb->client, 0x0c);
	if (fault || !l83_battery_sample(&sample))
		goto stop;
	sample.vbus = vbus;
	cc = i2c_smbus_read_byte_data(usb->cc, L83_WUSB_REG_STATUS);
	if (cc < 0 || (cc & L83_SOURCE_MASK) != L83_SOURCE_PRESENT)
		goto stop;
	if (!l83_step(&usb->policy, &sample, type))
		goto stop;
	if ((type == L83_FLOAT || type == L83_NONSTANDARD) &&
	    l83_cc_iinlim(cc) == 500)
		usb->policy.input = 500;
	ret = l83_program(usb, &sample);
	if (!ret)
		goto notify;
	dev_warn_ratelimited(&usb->client->dev, "charge configuration failed: %d\n", ret);
stop:
	if (l83_inhibit(usb))
		dev_err_ratelimited(&usb->client->dev, "cannot inhibit charging\n");
notify:
	if (full != usb->policy.full)
		power_supply_changed(usb->psy);
}
