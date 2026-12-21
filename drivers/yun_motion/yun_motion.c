// SPDX-License-Identifier: GPL-2.0
/* Redmi Pad sensor hub to IIO. The SCP owns the physical bus and calibration. */
#include <linux/delay.h>
#include <linux/iio/iio.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/workqueue.h>
#include "hf_manager.h"

#define AXIS(kind, axis, idx) {                         \
	.type = kind, .modified = 1,                     \
	.channel2 = IIO_MOD_##axis, .address = idx,      \
	.info_mask_separate = BIT(IIO_CHAN_INFO_RAW),    \
	.info_mask_shared_by_type = BIT(IIO_CHAN_INFO_SCALE), \
}

#define AXES(kind) { AXIS(kind, X, 0), AXIS(kind, Y, 1), AXIS(kind, Z, 2) }
static const struct iio_chan_spec accel[] = AXES(IIO_ACCEL);
static const struct iio_chan_spec gyro[] = AXES(IIO_ANGL_VEL);

struct motion {
	struct hf_client *client;
	struct sensor_info sensor;
	struct mutex lock;
	struct delayed_work stop;
	bool active;
	s32 xyz[3];
	s64 cached_at;
	unsigned long expires;
	struct hf_manager_event events[16];
};

static struct iio_dev *devices[2];

static int set_stream(struct motion *m, bool on)
{
	struct hf_manager_batch batch = { .delay = 40 * NSEC_PER_MSEC };
	struct hf_manager_cmd cmd = {
		.sensor_type = m->sensor.sensor_type,
		.action = on ? HF_MANAGER_SENSOR_ENABLE : HF_MANAGER_SENSOR_DISABLE,
		.length = sizeof(batch),
	};
	int ret;

	memcpy(cmd.data, &batch, sizeof(batch));
	ret = hf_client_control_sensor(m->client, &cmd);
	if (!ret || !on)
		m->active = on;
	m->cached_at = 0;
	return ret;
}

/* hf_client_destroy alone does not stop an active SCP subscription. */
static void stop_idle(struct work_struct *work)
{
	struct motion *m = container_of(to_delayed_work(work), struct motion, stop);

	mutex_lock(&m->lock);
	if (m->active && time_after_eq(jiffies, m->expires))
		set_stream(m, false);
	mutex_unlock(&m->lock);
}

static int sample(struct motion *m)
{
	s64 now = ktime_get_boottime_ns();
	unsigned long deadline = jiffies + msecs_to_jiffies(450);
	int ret, n, i;
	bool valid = false;

	/* Consecutive sysfs reads of x, y and z should see one vector. */
	if (m->cached_at && now - m->cached_at < 20 * NSEC_PER_MSEC)
		return 0;
	if (!m->active) {
		ret = set_stream(m, true);
		if (ret)
			return ret;
	}

	do {
		/* Drain older samples accumulated between desktop polls. */
		n = hf_client_poll_sensor_timeout(m->client, m->events,
				ARRAY_SIZE(m->events), msecs_to_jiffies(150));
		if (n < 0 && n != -ETIMEDOUT)
			return n;
		for (i = 0; i < n; i++) {
			struct hf_manager_event *e = &m->events[i];

			if (e->action != DATA_ACTION ||
			    e->sensor_type != m->sensor.sensor_type ||
			    e->timestamp < now - 100 * NSEC_PER_MSEC)
				continue;
			memcpy(m->xyz, e->word, sizeof(m->xyz));
			valid = true;
		}
		if (valid && n < (int)ARRAY_SIZE(m->events)) {
			m->cached_at = ktime_get_boottime_ns();
			return 0;
		}
	} while (time_before(jiffies, deadline));

	set_stream(m, false);
	return -ETIMEDOUT;
}

static int motion_read(struct iio_dev *dev, const struct iio_chan_spec *ch,
		       int *val, int *val2, long mask)
{
	struct motion *m = iio_priv(dev);
	int ret;

	if (mask == IIO_CHAN_INFO_SCALE) {
		*val = 1;
		*val2 = m->sensor.gain;
		return IIO_VAL_FRACTIONAL;
	}
	if (mask != IIO_CHAN_INFO_RAW)
		return -EINVAL;

	mutex_lock(&m->lock);
	ret = sample(m);
	if (!ret)
		*val = m->xyz[ch->address];
	if (m->active) {
		m->expires = jiffies + HZ;
		mod_delayed_work(system_wq, &m->stop, HZ);
	}
	mutex_unlock(&m->lock);
	return ret ?: IIO_VAL_INT;
}

static const struct iio_info motion_info = { .read_raw = motion_read };

static int add_sensor(int index, u8 type)
{
	struct iio_dev *dev;
	struct motion *m;
	int ret, tries;

	dev = iio_device_alloc(NULL, sizeof(*m));
	if (!dev)
		return -ENOMEM;
	m = iio_priv(dev);
	mutex_init(&m->lock);
	INIT_DELAYED_WORK(&m->stop, stop_idle);
	m->client = hf_client_create();
	if (!m->client) {
		ret = -ENOMEM;
		goto free;
	}
	/* The firmware publishes its list asynchronously after sensorhub loads. */
	if (type == SENSOR_TYPE_ACCELEROMETER) {
		for (tries = 0; tries < 50; tries++) {
			if (!hf_client_find_sensor(m->client, type))
				break;
			if (msleep_interruptible(100)) {
				ret = -EINTR;
				goto destroy;
			}
		}
	}
	if (hf_client_get_sensor_info(m->client, type, &m->sensor) ||
	    !m->sensor.gain || m->sensor.gain > INT_MAX) {
		ret = -ENODEV;
		goto destroy;
	}
	dev->name = m->sensor.name;
	dev->channels = type == SENSOR_TYPE_ACCELEROMETER ? accel : gyro;
	dev->num_channels = ARRAY_SIZE(accel);
	dev->modes = INDIO_DIRECT_MODE;
	dev->info = &motion_info;
	ret = iio_device_register(dev);
	if (!ret) {
		devices[index] = dev;
		return 0;
	}
destroy:
	hf_client_destroy(m->client);
free:
	iio_device_free(dev);
	return ret;
}

static int __init motion_init(void)
{
	int ret = add_sensor(0, SENSOR_TYPE_ACCELEROMETER);

	if (ret)
		return ret;
	/* A BMA4xy alone cannot measure angular velocity. */
	ret = add_sensor(1, SENSOR_TYPE_GYROSCOPE);
	if (ret && ret != -ENODEV)
		pr_warn("yun_motion: gyro registration failed (%d)\n", ret);
	return 0;
}

static void __exit motion_exit(void)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(devices); i++) {
		struct iio_dev *dev = devices[i];
		struct motion *m;

		if (!dev)
			continue;
		m = iio_priv(dev);
		iio_device_unregister(dev);
		cancel_delayed_work_sync(&m->stop);
		if (m->active)
			set_stream(m, false);
		hf_client_destroy(m->client);
		iio_device_free(dev);
	}
}

module_init(motion_init);
module_exit(motion_exit);
MODULE_DESCRIPTION("Yunluo SCP motion sensors via Linux IIO");
MODULE_LICENSE("GPL");
