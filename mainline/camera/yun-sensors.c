// SPDX-License-Identifier: GPL-2.0-only
/* Redmi Pad L83 camera power sequencing, preview mode and CN3927AF. */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regulator/consumer.h>
#include <linux/unaligned.h>

#include "redmi-camera.h"
#define REDMI_SENSOR_TABLES
#include "tables.h"

struct sensors {
	struct i2c_client *client[2], *af, *eeprom[2];
	struct redmi_isp_calibration cal[2];
	struct gpio_desc *rst[2], *avdd[2], *dvdd;
	struct regulator *vio, *vcore, *vaf;
	struct clk *mclk[2];
	bool lens, powered, streaming;
	int slot;
};

static int read8(struct i2c_client *c, u16 reg)
{
	u8 addr[] = { reg >> 8, reg }, val;
	struct i2c_msg msgs[] = {
		{ .addr = c->addr, .buf = addr, .len = 2 },
		{ .addr = c->addr, .buf = &val, .len = 1, .flags = I2C_M_RD },
	};
	int ret = i2c_transfer(c->adapter, msgs, 2);

	return ret == 2 ? val : ret < 0 ? ret : -EIO;
}

static int send(struct i2c_client *c, u16 reg, u16 val, int len)
{
	u8 data[] = { reg >> 8, reg, len == 4 ? val >> 8 : val, val };
	int ret = i2c_master_send(c, data, len);

	return ret == len ? 0 : ret < 0 ? ret : -EIO;
}

/* L83 calibration blocks contain a validity byte, payload and (sum % 255)
 * + 1. A combined transfer writes only the EEPROM's two-byte read offset.
 * Do not expose the module serial number or any unrelated EEPROM region.
 */
static int read_block(struct i2c_client *c, u16 off, u8 *data, unsigned int len)
{
	unsigned int i, sum = 0;
	int ret;

	for (i = 0; i < len; i += 32) {
		u8 addr[] = { (off + i) >> 8, off + i };
		struct i2c_msg msg[] = {
			{ .addr = c->addr, .len = 2, .buf = addr },
			{ .addr = c->addr, .flags = I2C_M_RD,
			  .len = min(32U, len - i), .buf = data + i },
		};

		ret = i2c_transfer(c->adapter, msg, ARRAY_SIZE(msg));
		if (ret != ARRAY_SIZE(msg))
			return ret < 0 ? ret : -EIO;
	}
	for (i = 1; i < len - 1; i++)
		sum += data[i];
	return data[0] == 1 && data[len - 1] == sum % 255 + 1 ? 0 : -EBADMSG;
}

void redmi_calibrate(struct sensors *s, struct redmi_isp_calibration *cal)
{
	struct i2c_client *c = s->eeprom[s->slot];
	struct redmi_isp_calibration *cached = &s->cal[s->slot];
	u8 *data;
	unsigned int i;

	if (cached->valid == (REDMI_CAL_AWB | REDMI_CAL_LSC))
		goto done;
	data = kmalloc(1874, GFP_KERNEL);
	if (!data)
		goto done;
	if (!read_block(c, 0x750, data, 21)) {
		for (i = 0; i < 4; i++) {
			cached->unit[i] = get_unaligned_be16(data + 4 + i * 2);
			cached->golden[i] = get_unaligned_be16(data + 12 + i * 2);
			if (!cached->unit[i] || !cached->golden[i])
				break;
		}
		if (i == 4)
			cached->valid |= REDMI_CAL_AWB;
	}
	/* MTK slim table starts four bytes into the 1872-byte payload. */
	if (!read_block(c, 0x787, data, 1874) &&
	    get_unaligned_le16(data + 13) == REDMI_LSC_GRID &&
	    get_unaligned_le16(data + 15) == REDMI_LSC_GRID &&
	    get_unaligned_le16(data + 17) == REDMI_WIDTH &&
	    get_unaligned_le16(data + 19) == REDMI_HEIGHT) {
		for (i = 0; i < ARRAY_SIZE(cached->gain); i++) {
			u16 gain = get_unaligned_le16(data + 73 + i * 2);

			if (gain < 4096 || gain > 32768)
				break;
			cached->gain[i] = gain;
		}
		if (i == ARRAY_SIZE(cached->gain))
			cached->valid |= REDMI_CAL_LSC;
	}
	kfree(data);
	dev_info(&c->dev, "slot %u calibration: AWB %s, LSC %s\n", s->slot,
		 cached->valid & REDMI_CAL_AWB ? "valid" : "unavailable",
		 cached->valid & REDMI_CAL_LSC ? "valid" : "unavailable");
done:
	*cal = *cached;
}

static int motor(struct sensors *s, unsigned long pos)
{
	static const u16 init[] = { 0x8000, 0, 0xeca3, 0xa114, 0xf2f0, 0xdc51 };
	int i, ret;

	if (pos > 1023 || s->slot)
		return -EINVAL;
	if (!s->lens) {
		ret = regulator_enable(s->vaf);
		if (ret)
			return ret;
		usleep_range(5000, 6000);
		for (i = 0; i < ARRAY_SIZE(init); i++) {
			ret = send(s->af, init[i], 0, 2);
			if (ret) {
				regulator_disable(s->vaf);
				return ret;
			}
		}
		s->lens = true;
	}
	return send(s->af, pos << 4, 0, 2);
}

int redmi_sensor_stream(struct sensors *s, bool on)
{
	struct i2c_client *c = s->client[s->slot];
	int ret = s->slot ? send(c, 0xa00, on << 8, 4) : send(c, 0x100, on, 3);

	if (s->slot)
		usleep_range(10000, 11000);
	if (!ret)
		s->streaming = on;
	return ret;
}

void redmi_sensor_off(struct sensors *s)
{
	static const int park[] = { 200, 150, 100, 75, 50, 25 };
	int i, n = s->slot;

	if (!s->powered)
		return;
	if (s->streaming)
		redmi_sensor_stream(s, false);
	if (s->lens) {
		for (i = 0; i < ARRAY_SIZE(park); i++) {
			motor(s, park[i]);
			usleep_range(2000, 2500);
		}
		regulator_disable(s->vaf);
		s->lens = false;
	}
	gpiod_set_value_cansleep(s->rst[n], 1);
	usleep_range(1000, 1500);
	clk_disable_unprepare(s->mclk[n]);
	usleep_range(2000, 2500);
	if (n)
		regulator_disable(s->vcore);
	gpiod_set_value_cansleep(s->avdd[n], 0);
	usleep_range(1000, 1500);
	if (!n)
		gpiod_set_value_cansleep(s->dvdd, 0);
	usleep_range(1000, 1500);
	regulator_disable(s->vio);
	s->powered = s->streaming = false;
}

static int power(struct sensors *s, int n)
{
	struct i2c_client *c = s->client[n];
	int ret, hi, lo, i;

	s->slot = n;
	usleep_range(1000, 1500);
	ret = regulator_enable(s->vio);
	if (ret)
		return ret;
	usleep_range(1000, 1500);
	if (n) {
		gpiod_set_value_cansleep(s->avdd[n], 1);
		usleep_range(1000, 1500);
		ret = regulator_enable(s->vcore);
		if (ret)
			goto rails;
	} else {
		gpiod_set_value_cansleep(s->dvdd, 1);
		usleep_range(1000, 1500);
		gpiod_set_value_cansleep(s->avdd[n], 1);
	}
	usleep_range(2000, 2500);
	ret = clk_prepare_enable(s->mclk[n]);
	if (ret) {
		if (n)
			regulator_disable(s->vcore);
		goto rails;
	}
	s->powered = true;
	usleep_range(2000, 2500);
	gpiod_set_value_cansleep(s->rst[n], 0);
	for (i = 0; i < 3; i++) {
		usleep_range(3000, 3500);
		hi = read8(c, n ? 0xf17 : 0x3f0);
		lo = read8(c, n ? 0xf16 : 0x3f1);
		if (hi >= 0 && lo >= 0 && ((hi << 8) | lo) == (n ? 0x846 : 0x8a3))
			return 0;
	}
	dev_err(&c->dev, "slot %d failed ID check: %d %d\n", n, hi, lo);
	redmi_sensor_off(s);
	return -ENODEV;
rails:
	gpiod_set_value_cansleep(s->avdd[n], 0);
	if (!n)
		gpiod_set_value_cansleep(s->dvdd, 0);
	regulator_disable(s->vio);
	return ret;
}

int redmi_sensor_check(struct sensors *s)
{
	int val = read8(s->client[s->slot], s->slot ? 0xe : 0x101);

	if (val < 0)
		return val;
	return val == (s->slot ? 3 : 1) ? 0 : -EIO;
}

int redmi_sensor_prepare(struct sensors *s, unsigned int slot)
{
	const struct cam_reg *regs = slot ? hi846 : gc08a3;
	unsigned int count = slot ? ARRAY_SIZE(hi846) : ARRAY_SIZE(gc08a3);
	struct i2c_client *c = s->client[slot];
	int ret, i;

	ret = power(s, slot);
	if (ret)
		return ret;
	for (i = 0; i < count; i++) {
		ret = send(c, regs[i].reg, regs[i].val, slot ? 4 : 3);
		if (ret)
			goto fail;
	}
	/* GC08A3 horizontal flip and HI846 XY flip fix the Bayer phases. */
	ret = send(c, slot ? 0xe : 0x101, slot ? 3 : 1, 3);
	if (!ret)
		ret = redmi_sensor_stream(s, false);
	if (!ret)
		return 0;
fail:
	redmi_sensor_off(s);
	return ret;
}

static int set_exposure(struct sensors *s, u32 lines)
{
	struct i2c_client *c = s->client[s->slot];
	int ret;

	if (s->slot) {
		ret = send(c, 6, max(2526U, lines + 6), 4);
		if (!ret)
			ret = send(c, 0x73, 0, 3);
	} else {
		ret = send(c, 0x340, max(2548U, lines + 16) & ~1U, 4);
	}
	return ret ?: send(c, s->slot ? 0x74 : 0x202, lines, 4);
}

int redmi_sensor_adjust(struct sensors *s, const struct redmi_isp_settings *old,
			const struct redmi_isp_settings *p)
{
	struct i2c_client *c = s->client[s->slot];
	int ret;

	if (!s->slot && (!old || old->focus != p->focus)) {
		ret = motor(s, p->focus);
		if (ret)
			return ret;
	}
	if (!old || old->analogue != p->analogue) {
		ret = s->slot ? send(c, 0x77, p->analogue / 4 - 16, 4) :
				send(c, 0x204, p->analogue << 4, 4);
		if (ret)
			return ret;
	}
	if (!old || old->exposure != p->exposure)
		return set_exposure(s, p->exposure);
	return 0;
}

struct device *redmi_sensor_dev(struct sensors *s, enum redmi_block type)
{
	return type == LENS ? &s->af->dev : &s->client[type]->dev;
}

int redmi_sensor_probe(struct redmi_camera *cam)
{
	struct device *dev = cam->dev;
	struct sensors *s = devm_kzalloc(dev, sizeof(*s), GFP_KERNEL);
	int i;

	if (!s)
		return -ENOMEM;
	cam->sensors = s;
	s->vio = devm_regulator_get(dev, "vio");
	if (IS_ERR(s->vio))
		return PTR_ERR(s->vio);
	s->vcore = devm_regulator_get(dev, "vcore");
	if (IS_ERR(s->vcore))
		return PTR_ERR(s->vcore);
	s->vaf = devm_regulator_get(dev, "vaf");
	if (IS_ERR(s->vaf))
		return PTR_ERR(s->vaf);
	s->dvdd = devm_gpiod_get(dev, "dvdd", GPIOD_OUT_LOW);
	if (IS_ERR(s->dvdd))
		return PTR_ERR(s->dvdd);
	for (i = 0; i < 2; i++) {
		struct device_node *node;
		struct i2c_adapter *adap;

		s->rst[i] = devm_gpiod_get_index(dev, "reset", i, GPIOD_OUT_HIGH);
		if (IS_ERR(s->rst[i]))
			return PTR_ERR(s->rst[i]);
		s->avdd[i] = devm_gpiod_get_index(dev, "avdd", i, GPIOD_OUT_LOW);
		if (IS_ERR(s->avdd[i]))
			return PTR_ERR(s->avdd[i]);
		s->mclk[i] = devm_clk_get(dev, i ? "front" : "rear");
		if (IS_ERR(s->mclk[i]))
			return PTR_ERR(s->mclk[i]);
		if (clk_get_rate(s->mclk[i]) != 24000000)
			return -EINVAL;
		node = of_parse_phandle(dev->of_node, "i2c-buses", i);
		if (!node)
			return -EINVAL;
		adap = of_get_i2c_adapter_by_node(node);
		of_node_put(node);
		if (!adap)
			return -EPROBE_DEFER;
		s->client[i] = devm_i2c_new_dummy_device(dev, adap, i ? 0x20 : 0x10);
		s->eeprom[i] = devm_i2c_new_dummy_device(dev, adap, 0x51);
		if (!i)
			s->af = devm_i2c_new_dummy_device(dev, adap, 0xc);
		i2c_put_adapter(adap);
		if (IS_ERR(s->client[i]) || IS_ERR(s->af) || IS_ERR(s->eeprom[i]))
			return -ENODEV;
	}
	return 0;
}
