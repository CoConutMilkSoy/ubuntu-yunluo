// SPDX-License-Identifier: GPL-2.0-only
/* Redmi Pad: the AP owns SPI2 while the Android sensor hub is offline. */
#include <linux/delay.h>
#include <linux/iio/iio.h>
#include <linux/input.h>
#include <linux/module.h>
#include <linux/pm_runtime.h>
#include <linux/spi/spi.h>
#include <linux/unaligned.h>

#define BMA_ID		0x00
#define BMA_STATUS	0x03
#define BMA_READY	BIT(7)
#define BMA_DATA	0x12
#define BMA_RANGE	0x41
#define BMA_POWER	0x7d
#define BMA_ENABLE	BIT(2)

struct yun_accel {
	struct spi_device *spi;
	struct mutex lock;
	s64 timestamp;
	int xyz[3];
};

/* The first receive byte after each SPI command is a dummy byte. */
static int bma_read(struct spi_device *spi, u8 reg, u8 *data, size_t len)
{
	u8 cmd = reg | BIT(7);
	u8 buf[7];
	int ret;

	if (len > sizeof(buf) - 1)
		return -EINVAL;
	ret = spi_write_then_read(spi, &cmd, 1, buf, len + 1);
	if (!ret)
		memcpy(data, buf + 1, len);
	return ret;
}

static int bma_power(struct device *dev, bool on)
{
	u8 cmd[] = { BMA_POWER, on ? BMA_ENABLE : 0 };
	u8 control;
	int ret = spi_write_then_read(to_spi_device(dev), cmd, 2, NULL, 0);

	if (ret)
		return ret;
	usleep_range(1000, 1500);
	ret = bma_read(to_spi_device(dev), BMA_POWER, &control, 1);
	if (ret)
		return ret;
	return (control & BMA_ENABLE) == cmd[1] ? 0 : -EIO;
}

static int bma_suspend(struct device *dev)
{
	return bma_power(dev, false);
}

static int bma_resume(struct device *dev)
{
	struct yun_accel *acc = iio_priv(dev_get_drvdata(dev));
	u8 status;
	int i, ret = bma_power(dev, true);

	if (ret)
		return ret;
	/* Cold startup can take longer than three 100 Hz periods. */
	for (i = 0; i < 30; i++) {
		usleep_range(5000, 6000);
		ret = bma_read(acc->spi, BMA_STATUS, &status, 1);
		if (ret)
			break;
		if (status & BMA_READY) {
			acc->timestamp = 0;
			return 0;
		}
	}
	bma_power(dev, false);
	return ret ?: -ETIMEDOUT;
}

static int bma_sample(struct yun_accel *acc)
{
	u8 data[6];
	int ret;

	/* All three sysfs reads in one iio-sensor-proxy poll share a vector. */
	if (acc->timestamp && ktime_get_boottime_ns() - acc->timestamp < 20 * NSEC_PER_MSEC)
		return 0;
	ret = bma_read(acc->spi, BMA_DATA, data, sizeof(data));
	if (ret)
		return ret;

	/* Express acceleration in the panel frame, USB-C at the bottom. */
	acc->xyz[0] = (s16)get_unaligned_le16(data + 2);
	acc->xyz[1] = (s16)get_unaligned_le16(data);
	acc->xyz[2] = (s16)get_unaligned_le16(data + 4);
	acc->timestamp = ktime_get_boottime_ns();
	return 0;
}

static int bma_raw(struct iio_dev *indio, const struct iio_chan_spec *chan,
		   int *val, int *val2, long mask)
{
	struct yun_accel *acc = iio_priv(indio);
	struct device *dev = &acc->spi->dev;
	int ret;

	if (mask == IIO_CHAN_INFO_SCALE) {
		/* +/-4 g, 8192 counts per g. */
		*val = 0;
		*val2 = 1197101;
		return IIO_VAL_INT_PLUS_NANO;
	}
	if (mask != IIO_CHAN_INFO_RAW)
		return -EINVAL;

	ret = pm_runtime_resume_and_get(dev);
	if (ret < 0)
		return ret;
	mutex_lock(&acc->lock);
	ret = bma_sample(acc);
	if (!ret)
		*val = acc->xyz[chan->address];
	mutex_unlock(&acc->lock);
	pm_runtime_put_autosuspend(dev);
	return ret ?: IIO_VAL_INT;
}

#define BMA_AXIS(axis, idx) { \
	.type = IIO_ACCEL, .modified = 1, .channel2 = IIO_MOD_##axis, \
	.address = idx, .info_mask_separate = BIT(IIO_CHAN_INFO_RAW), \
	.info_mask_shared_by_type = BIT(IIO_CHAN_INFO_SCALE), \
}
static const struct iio_chan_spec bma_channels[] = {
	BMA_AXIS(X, 0), BMA_AXIS(Y, 1), BMA_AXIS(Z, 2),
};
static const struct iio_info bma_info = { .read_raw = bma_raw };

static void bma_stop(void *ptr)
{
	struct device *dev = ptr;

	pm_runtime_disable(dev);
	pm_runtime_dont_use_autosuspend(dev);
	if (!pm_runtime_status_suspended(dev))
		bma_suspend(dev);
}

static int bma_register_tablet_mode(struct device *dev)
{
	struct input_dev *tablet;
	int ret;

	/* This board has no keyboard-dock tablet switch. Without one, Mutter
	 * clears touch-mode whenever a mouse is present and hides rotation.
	 * Expose the always-on slate mode as a standard input switch.
	 */
	tablet = devm_input_allocate_device(dev);
	if (!tablet)
		return -ENOMEM;
	tablet->name = "yunluo-tablet-mode";
	tablet->phys = "yunluo-tablet-mode/input0";
	tablet->id.bustype = BUS_HOST;
	__set_bit(EV_SW, tablet->evbit);
	__set_bit(SW_TABLET_MODE, tablet->swbit);
	input_report_switch(tablet, SW_TABLET_MODE, 1);
	ret = input_register_device(tablet);
	if (ret)
		dev_err_probe(dev, ret, "failed to register tablet mode switch\n");
	return ret;
}

static int bma_probe(struct spi_device *spi)
{
	struct device *dev = &spi->dev;
	struct iio_dev *indio;
	struct yun_accel *acc;
	u8 id, range;
	int ret;

	/* MT6789 defaults can read ID but silently lose power writes. */
	spi->cs_setup = (struct spi_delay){ .value = 200, .unit = SPI_DELAY_UNIT_NSECS };
	spi->cs_hold = spi->cs_setup;

	/* First transaction selects SPI after a power cycle. */
	ret = bma_read(spi, BMA_ID, &id, 1);
	if (ret)
		return ret;
	usleep_range(1000, 1500);
	ret = bma_read(spi, BMA_ID, &id, 1);
	if (ret)
		return ret;
	if (id != 0x10)
		return dev_err_probe(dev, -ENODEV, "unexpected sensor ID %#x\n", id);
	ret = bma_read(spi, BMA_RANGE, &range, 1);
	if (ret)
		return ret;
	if ((range & 3) != 1)
		return dev_err_probe(dev, -EINVAL, "unexpected range %#x\n", range);

	indio = devm_iio_device_alloc(dev, sizeof(*acc));
	if (!indio)
		return -ENOMEM;
	acc = iio_priv(indio);
	acc->spi = spi;
	mutex_init(&acc->lock);
	spi_set_drvdata(spi, indio);
	indio->name = "yunluo-bma4xy";
	indio->info = &bma_info;
	indio->modes = INDIO_DIRECT_MODE;
	indio->channels = bma_channels;
	indio->num_channels = ARRAY_SIZE(bma_channels);

	ret = bma_suspend(dev);
	if (ret)
		return ret;
	pm_runtime_set_suspended(dev);
	pm_runtime_set_autosuspend_delay(dev, 1000);
	pm_runtime_use_autosuspend(dev);
	pm_runtime_enable(dev);
	ret = devm_add_action_or_reset(dev, bma_stop, dev);
	if (ret)
		return ret;
	ret = bma_register_tablet_mode(dev);
	if (ret)
		return ret;
	return devm_iio_device_register(dev, indio);
}

static const struct dev_pm_ops bma_pm = {
	RUNTIME_PM_OPS(bma_suspend, bma_resume, NULL)
	SYSTEM_SLEEP_PM_OPS(pm_runtime_force_suspend, pm_runtime_force_resume)
};
static const struct of_device_id bma_match[] = {
	{ .compatible = "xiaomi,yunluo-bma4xy" }, {}
};
MODULE_DEVICE_TABLE(of, bma_match);
static const struct spi_device_id bma_ids[] = {
	{ "yunluo-bma4xy" }, {}
};
MODULE_DEVICE_TABLE(spi, bma_ids);
static struct spi_driver bma_driver = {
	.driver = {
		.name = "yunluo-bma4xy",
		.of_match_table = bma_match,
		.pm = pm_ptr(&bma_pm),
	},
	.id_table = bma_ids,
	.probe = bma_probe,
};
module_spi_driver(bma_driver);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Redmi Pad Bosch BMA4xy accelerometer and tablet mode");
