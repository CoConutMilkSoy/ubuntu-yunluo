// SPDX-License-Identifier: GPL-2.0-only
/* Bosch BMA4xy, SPI variant used on the Xiaomi Redmi Pad L83. */
#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/hrtimer.h>
#include <linux/module.h>
#include <linux/pm_runtime.h>
#include <linux/regmap.h>
#include <linux/spi/spi.h>

#include <linux/iio/buffer.h>
#include <linux/iio/iio.h>
#include <linux/iio/trigger.h>
#include <linux/iio/trigger_consumer.h>
#include <linux/iio/triggered_buffer.h>

#define BMA_ID			0x00
#define BMA_ID_L83		0x10
#define BMA_STATUS		0x03
#define BMA_READY		BIT(7)
#define BMA_DATA		0x12
#define BMA_RANGE		0x41
#define BMA_RANGE_MASK		GENMASK(1, 0)
#define BMA_RANGE_4G		1
#define BMA_POWER		0x7d
#define BMA_ENABLE		BIT(2)
#define BMA_SAMPLE_BYTES	6

struct bma4xy_scan {
	__le16 xyz[3];
	s64 timestamp __aligned(8);
};

struct bma4xy {
	struct regmap *regmap;
	struct iio_mount_matrix orientation;
	struct iio_trigger *trigger;
	struct hrtimer timer;
	struct mutex lock; /* serialize direct and triggered reads of scan */
	s64 last_read;
	struct bma4xy_scan scan;
};

static int bma4xy_spi_read(void *ctx, const void *reg, size_t reglen,
			   void *val, size_t len)
{
	u8 buf[BMA_SAMPLE_BYTES + 1];
	int ret;

	/* Only reads have a dummy byte between the address and payload. */
	if (reglen != 1 || len > BMA_SAMPLE_BYTES)
		return -EINVAL;
	ret = spi_write_then_read(ctx, reg, reglen, buf, len + 1);
	if (!ret)
		memcpy(val, buf + 1, len);
	return ret;
}

static int bma4xy_spi_write(void *ctx, const void *buf, size_t len)
{
	return spi_write_then_read(ctx, buf, len, NULL, 0);
}

static const struct regmap_bus bma4xy_bus = {
	.read = bma4xy_spi_read,
	.write = bma4xy_spi_write,
	.read_flag_mask = BIT(7),
	.max_raw_read = BMA_SAMPLE_BYTES,
};

static const struct regmap_config bma4xy_regmap = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = BMA_POWER,
};

static int bma4xy_power(struct bma4xy *acc, bool on)
{
	unsigned int control;
	int ret;

	ret = regmap_update_bits(acc->regmap, BMA_POWER, BMA_ENABLE, on ? BMA_ENABLE : 0);
	if (ret)
		return ret;
	usleep_range(1000, 1500);
	ret = regmap_read(acc->regmap, BMA_POWER, &control);
	if (ret)
		return ret;
	return !!(control & BMA_ENABLE) == on ? 0 : -EIO;
}

static int bma4xy_runtime_suspend(struct device *dev)
{
	return bma4xy_power(iio_priv(dev_get_drvdata(dev)), false);
}

static int bma4xy_runtime_resume(struct device *dev)
{
	struct bma4xy *acc = iio_priv(dev_get_drvdata(dev));
	unsigned int status;
	int ret;

	ret = bma4xy_power(acc, true);
	if (ret)
		return ret;
	/* Cold start can take longer than three output periods. */
	ret = regmap_read_poll_timeout(acc->regmap, BMA_STATUS, status,
				       status & BMA_READY, 5000, 180000);
	if (ret)
		bma4xy_power(acc, false);
	acc->last_read = 0;
	return ret;
}

static int bma4xy_sample(struct bma4xy *acc, bool fresh)
{
	int ret;

	/* A series of direct sysfs reads should return one coherent vector.
	 * Buffered users always receive a new burst in sensor coordinates.
	 */
	if (!fresh && acc->last_read &&
	    ktime_get_boottime_ns() - acc->last_read < 10 * NSEC_PER_MSEC)
		return 0;
	ret = regmap_bulk_read(acc->regmap, BMA_DATA, acc->scan.xyz, BMA_SAMPLE_BYTES);
	if (!ret)
		acc->last_read = ktime_get_boottime_ns();
	return ret;
}

static int bma4xy_read_raw(struct iio_dev *indio, const struct iio_chan_spec *chan,
			   int *val, int *val2, long mask)
{
	struct bma4xy *acc = iio_priv(indio);
	struct device *dev = indio->dev.parent;
	int ret;

	if (mask == IIO_CHAN_INFO_SCALE) {
		/* +/-4 g, 8192 counts/g. */
		*val = 0;
		*val2 = 1197101;
		return IIO_VAL_INT_PLUS_NANO;
	}
	if (mask != IIO_CHAN_INFO_RAW)
		return -EINVAL;

	ret = pm_runtime_resume_and_get(dev);
	if (ret < 0)
		return ret;
	scoped_guard(mutex, &acc->lock) {
		ret = bma4xy_sample(acc, false);
		if (!ret)
			*val = (s16)le16_to_cpu(acc->scan.xyz[chan->scan_index]);
	}
	pm_runtime_put_autosuspend(dev);
	return ret ?: IIO_VAL_INT;
}

static const struct iio_mount_matrix *
bma4xy_mount(const struct iio_dev *indio, const struct iio_chan_spec *chan)
{
	struct bma4xy *acc = iio_priv(indio);

	return &acc->orientation;
}

static const struct iio_chan_spec_ext_info bma4xy_ext[] = {
	IIO_MOUNT_MATRIX(IIO_SHARED_BY_DIR, bma4xy_mount),
	{ }
};

#define BMA_AXIS(axis, idx) {						\
	.type = IIO_ACCEL, .modified = 1, .channel2 = IIO_MOD_##axis,	\
	.info_mask_separate = BIT(IIO_CHAN_INFO_RAW),			\
	.info_mask_shared_by_type = BIT(IIO_CHAN_INFO_SCALE),		\
	.ext_info = bma4xy_ext, .scan_index = idx,			\
	.scan_type = { .sign = 's', .realbits = 16, .storagebits = 16,	\
		       .endianness = IIO_LE },				\
}

static const struct iio_chan_spec bma4xy_channels[] = {
	BMA_AXIS(X, 0), BMA_AXIS(Y, 1), BMA_AXIS(Z, 2),
	IIO_CHAN_SOFT_TIMESTAMP(3),
};

static const unsigned long bma4xy_masks[] = { GENMASK(2, 0), 0 };

static const struct iio_info bma4xy_info = {
	.read_raw = bma4xy_read_raw,
};

static irqreturn_t bma4xy_capture(int irq, void *arg)
{
	struct iio_poll_func *pf = arg;
	struct iio_dev *indio = pf->indio_dev;
	struct bma4xy *acc = iio_priv(indio);

	scoped_guard(mutex, &acc->lock) {
		if (!bma4xy_sample(acc, true))
			iio_push_to_buffers_with_ts(indio, &acc->scan, sizeof(acc->scan),
						    pf->timestamp);
	}
	iio_trigger_notify_done(indio->trig);
	return IRQ_HANDLED;
}

static int bma4xy_preenable(struct iio_dev *indio)
{
	return pm_runtime_resume_and_get(indio->dev.parent);
}

static int bma4xy_postdisable(struct iio_dev *indio)
{
	pm_runtime_put_autosuspend(indio->dev.parent);
	return 0;
}

static const struct iio_buffer_setup_ops bma4xy_buffer_ops = {
	.preenable = bma4xy_preenable,
	.postdisable = bma4xy_postdisable,
};

/* Android routes data-ready to the SCP. The AP can only sample over SPI.
 * Trigger at 10 Hz while a buffer is enabled, with no idle polling.
 */
static enum hrtimer_restart bma4xy_tick(struct hrtimer *timer)
{
	struct bma4xy *acc = container_of(timer, struct bma4xy, timer);

	hrtimer_forward_now(timer, ms_to_ktime(100));
	iio_trigger_poll(acc->trigger);
	return HRTIMER_RESTART;
}

static int bma4xy_set_trigger(struct iio_trigger *trigger, bool enable)
{
	struct bma4xy *acc = iio_trigger_get_drvdata(trigger);

	if (enable)
		hrtimer_start(&acc->timer, ms_to_ktime(1), HRTIMER_MODE_REL_HARD);
	else
		hrtimer_cancel(&acc->timer);
	return 0;
}

static const struct iio_trigger_ops bma4xy_trigger_ops = {
	.set_trigger_state = bma4xy_set_trigger,
	.validate_device = iio_trigger_validate_own_device,
};

static void bma4xy_stop(void *ptr)
{
	struct device *dev = ptr;
	struct bma4xy *acc = iio_priv(dev_get_drvdata(dev));

	hrtimer_cancel(&acc->timer);
	pm_runtime_disable(dev);
	pm_runtime_dont_use_autosuspend(dev);
	if (!pm_runtime_status_suspended(dev))
		bma4xy_runtime_suspend(dev);
}

static int bma4xy_probe(struct spi_device *spi)
{
	struct device *dev = &spi->dev;
	struct iio_dev *indio;
	struct bma4xy *acc;
	unsigned int id, range;
	int ret;

	indio = devm_iio_device_alloc(dev, sizeof(*acc));
	if (!indio)
		return -ENOMEM;
	acc = iio_priv(indio);
	acc->regmap = devm_regmap_init(dev, &bma4xy_bus, spi, &bma4xy_regmap);
	if (IS_ERR(acc->regmap))
		return PTR_ERR(acc->regmap);
	mutex_init(&acc->lock);
	spi_set_drvdata(spi, indio);

	/* First transaction selects SPI after power-up. */
	ret = regmap_read(acc->regmap, BMA_ID, &id);
	if (ret)
		return ret;
	usleep_range(1000, 1500);
	ret = regmap_read(acc->regmap, BMA_ID, &id);
	if (ret)
		return ret;
	if (id != BMA_ID_L83)
		return dev_err_probe(dev, -ENODEV, "unexpected sensor ID %#x\n", id);
	ret = regmap_read(acc->regmap, BMA_RANGE, &range);
	if (ret)
		return ret;
	if (FIELD_GET(BMA_RANGE_MASK, range) != BMA_RANGE_4G)
		return dev_err_probe(dev, -EINVAL, "unexpected range %#x\n", range);

	ret = iio_read_mount_matrix(dev, &acc->orientation);
	if (ret)
		return ret;
	indio->name = "bma4xy";
	indio->info = &bma4xy_info;
	indio->modes = INDIO_DIRECT_MODE;
	indio->channels = bma4xy_channels;
	indio->num_channels = ARRAY_SIZE(bma4xy_channels);
	indio->available_scan_masks = bma4xy_masks;
	hrtimer_setup(&acc->timer, bma4xy_tick, CLOCK_MONOTONIC, HRTIMER_MODE_REL_HARD);
	ret = bma4xy_power(acc, false);
	if (ret)
		return dev_err_probe(dev, ret, "failed to idle accelerometer\n");
	pm_runtime_set_suspended(dev);
	pm_runtime_set_autosuspend_delay(dev, 1000);
	pm_runtime_use_autosuspend(dev);
	pm_runtime_enable(dev);
	ret = devm_add_action_or_reset(dev, bma4xy_stop, dev);
	if (ret)
		return ret;

	acc->trigger = devm_iio_trigger_alloc(dev, "%s-dev%d", indio->name, iio_device_id(indio));
	if (!acc->trigger)
		return -ENOMEM;
	acc->trigger->ops = &bma4xy_trigger_ops;
	iio_trigger_set_drvdata(acc->trigger, acc);
	ret = devm_iio_trigger_register(dev, acc->trigger);
	if (ret)
		return ret;
	ret = devm_iio_triggered_buffer_setup(dev, indio, iio_pollfunc_store_time,
					     bma4xy_capture, &bma4xy_buffer_ops);
	if (ret)
		return ret;
	indio->trig = iio_trigger_get(acc->trigger);
	return devm_iio_device_register(dev, indio);
}

static int bma4xy_suspend(struct device *dev)
{
	struct iio_dev *indio = dev_get_drvdata(dev);
	int ret;

	ret = iio_device_suspend_triggering(indio);
	if (ret)
		return ret;
	ret = pm_runtime_force_suspend(dev);
	if (ret)
		iio_device_resume_triggering(indio);
	return ret;
}

static int bma4xy_resume(struct device *dev)
{
	int ret = pm_runtime_force_resume(dev);

	return ret ?: iio_device_resume_triggering(dev_get_drvdata(dev));
}

static const struct dev_pm_ops bma4xy_pm = {
	RUNTIME_PM_OPS(bma4xy_runtime_suspend, bma4xy_runtime_resume, NULL)
	SYSTEM_SLEEP_PM_OPS(bma4xy_suspend, bma4xy_resume)
};

static const struct of_device_id bma4xy_match[] = {
	{ .compatible = "xiaomi,yunluo-bma4xy" }, { }
};
MODULE_DEVICE_TABLE(of, bma4xy_match);

static const struct spi_device_id bma4xy_ids[] = {
	{ "yunluo-bma4xy" }, { }
};
MODULE_DEVICE_TABLE(spi, bma4xy_ids);

static struct spi_driver bma4xy_driver = {
	.driver = {
		.name = "bma4xy-spi",
		.of_match_table = bma4xy_match,
		.pm = pm_ptr(&bma4xy_pm),
	},
	.id_table = bma4xy_ids,
	.probe = bma4xy_probe,
};
module_spi_driver(bma4xy_driver);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Bosch BMA4xy SPI accelerometer for L83");
