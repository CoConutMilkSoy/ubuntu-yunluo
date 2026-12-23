// SPDX-License-Identifier: GPL-2.0-only
/* Redmi Pad L83 camera power sequencing, preview mode and CN3927AF. */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regulator/consumer.h>
#include <linux/unaligned.h>

struct cam_reg { u16 reg; u32 val; };
#include "tables.h"

struct sensors {
	struct miscdevice misc;
	struct i2c_client *client[2], *af;
	struct gpio_desc *rst[2], *avdd[2], *dvdd;
	struct regulator *vio, *vcore, *vaf;
	struct clk *mclk[2];
	struct mutex lock;
	bool opened, lens, powered, streaming;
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

static int stream(struct sensors *s, bool on)
{
	struct i2c_client *c = s->client[s->slot];
	int ret = s->slot ? send(c, 0xa00, on << 8, 4) : send(c, 0x100, on, 3);

	if (s->slot)
		msleep(10);
	if (!ret)
		s->streaming = on;
	return ret;
}

static void off(struct sensors *s)
{
	static const int park[] = { 200, 150, 100, 75, 50, 25 };
	int i, n = s->slot;

	if (!s->powered)
		return;
	if (s->streaming)
		stream(s, false);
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
			return (hi << 8) | lo;
	}
	dev_err(&c->dev, "slot %d failed ID check: %d %d\n", n, hi, lo);
	off(s);
	return -ENODEV;
rails:
	gpiod_set_value_cansleep(s->avdd[n], 0);
	if (!n)
		gpiod_set_value_cansleep(s->dvdd, 0);
	regulator_disable(s->vio);
	return ret;
}

static int command(struct sensors *s, unsigned int cmd, unsigned long arg)
{
	int n = s->slot, i, ret;
	struct i2c_client *c = s->client[n];
	const struct cam_reg *table = n ? hi846 : gc08a3;

	if (cmd == 1)
		return arg > 1 || s->powered ? -EINVAL : power(s, arg);
	if (!s->powered)
		return -EPIPE;
	switch (cmd) {
	case 2:
		if (s->streaming)
			return -EBUSY;
		for (i = 0; i < (n ? ARRAY_SIZE(hi846) : ARRAY_SIZE(gc08a3)); i++) {
			ret = send(c, table[i].reg, table[i].val, n ? 4 : 3);
			if (ret)
				return ret;
		}
		return send(c, n ? 0xe : 0x101, n ? 3 : 1, 3);
	case 3:
		return stream(s, !!arg);
	case 4:
		arg = clamp_t(unsigned long, arg, 64, 1024);
		return n ? send(c, 0x77, arg / 4 - 16, 4) : send(c, 0x204, arg << 4, 4);
	case 5:
		if (arg > 65518 || arg < (n ? 6 : 2))
			return -ERANGE;
		if (n) {
			ret = send(c, 6, max(2526UL, arg + 6), 4);
			if (!ret)
				ret = send(c, 0x73, 0, 3);
		} else {
			ret = send(c, 0x340, max(2548UL, arg + 16) & ~1UL, 4);
		}
		return ret ?: send(c, n ? 0x74 : 0x202, arg, 4);
	case 6:
		return motor(s, arg);
	case 7:
		return read8(c, n ? 0xe : 0x101);
	default:
		return -ENOTTY;
	}
}

static long control(struct file *f, unsigned int cmd, unsigned long arg)
{
	struct sensors *s = f->private_data;

	guard(mutex)(&s->lock);
	if ((cmd & ~0xffU) != 0x5900)
		return -ENOTTY;
	return command(s, cmd & 0xff, arg);
}

static int acquire(struct inode *ino, struct file *f)
{
	struct sensors *s = container_of(f->private_data, struct sensors, misc);

	guard(mutex)(&s->lock);
	if (s->opened)
		return -EBUSY;
	f->private_data = s;
	s->opened = true;
	return 0;
}

static int release(struct inode *ino, struct file *f)
{
	struct sensors *s = f->private_data;

	guard(mutex)(&s->lock);
	off(s);
	s->opened = false;
	return 0;
}

static const struct file_operations ops = {
	.owner = THIS_MODULE, .open = acquire, .release = release, .unlocked_ioctl = control,
};

static int sensors_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct sensors *s = devm_kzalloc(dev, sizeof(*s), GFP_KERNEL);
	int i;

	if (!s)
		return -ENOMEM;
	mutex_init(&s->lock);
#define GET(field, expr) do { s->field = (expr); if (IS_ERR(s->field)) return PTR_ERR(s->field); } while (0)
	GET(vio, devm_regulator_get(dev, "vio"));
	GET(vcore, devm_regulator_get(dev, "vcore"));
	GET(vaf, devm_regulator_get(dev, "vaf"));
	GET(dvdd, devm_gpiod_get(dev, "dvdd", GPIOD_OUT_LOW));
	for (i = 0; i < 2; i++) {
		struct device_node *node;
		struct i2c_adapter *adap;

		GET(rst[i], devm_gpiod_get_index(dev, "reset", i, GPIOD_OUT_HIGH));
		GET(avdd[i], devm_gpiod_get_index(dev, "avdd", i, GPIOD_OUT_LOW));
		GET(mclk[i], devm_clk_get(dev, i ? "front" : "rear"));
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
		if (!i)
			s->af = devm_i2c_new_dummy_device(dev, adap, 0xc);
		i2c_put_adapter(adap);
		if (IS_ERR(s->client[i]) || IS_ERR(s->af))
			return -ENODEV;
	}
#undef GET
	s->misc = (struct miscdevice){ .minor = MISC_DYNAMIC_MINOR, .name = "yun-sensors",
					.fops = &ops, .mode = 0600, .parent = dev };
	platform_set_drvdata(pdev, s);
	return misc_register(&s->misc);
}

static void sensors_remove(struct platform_device *pdev)
{
	struct sensors *s = platform_get_drvdata(pdev);

	misc_deregister(&s->misc);
	off(s);
}

static const struct of_device_id ids[] = {
	{ .compatible = "xiaomi,yunluo-camera-sensors" }, {}
};
MODULE_DEVICE_TABLE(of, ids);
static struct platform_driver sensors_driver = {
	.driver = { .name = "yun-sensors", .of_match_table = ids, .suppress_bind_attrs = true },
	.probe = sensors_probe, .remove = sensors_remove,
};
module_platform_driver(sensors_driver);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Redmi Pad GC08A3 and HI846 camera sensor control");
