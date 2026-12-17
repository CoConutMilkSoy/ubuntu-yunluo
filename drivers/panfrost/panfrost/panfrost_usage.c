// SPDX-License-Identifier: GPL-2.0
/* Scheduler occupancy, not shader core utilization. One in-flight job per JS. */
#include <linux/device.h>
#include <linux/ktime.h>
#include <linux/math64.h>
#include "panfrost_device.h"

/* Caller holds the per-GPU usage lock, including while reading the clock. */
static void usage_update(struct panfrost_usage *u, u64 now)
{
	u64 elapsed = now - u->last;
	u64 window = now - u->start;

	if (u->slots)
		u->busy += elapsed;
	else
		u->idle += elapsed;
	u->last = now;
	if (window >= NSEC_PER_SEC / 4) {
		u->percent = div64_u64((u->busy - u->base) * 100, window);
		u->base = u->busy;
		u->start = now;
	}
}

void panfrost_usage_event(struct panfrost_device *pfdev, unsigned int slot,
			  enum panfrost_usage_event event)
{
	struct panfrost_usage *u = &pfdev->usage;
	unsigned long flags;

	if (slot >= NUM_JOB_SLOTS)
		return;
	spin_lock_irqsave(&u->lock, flags);
	usage_update(u, ktime_get_ns());
	if (event == PAN_USAGE_START) {
		if (!(u->slots & BIT(slot))) {
			u->slots |= BIT(slot);
			u->submitted++;
		}
	} else if (u->slots & BIT(slot)) {
		u->slots &= ~BIT(slot);
		if (event == PAN_USAGE_DONE)
			u->completed++;
	}
	spin_unlock_irqrestore(&u->lock, flags);
}

static ssize_t usage_show(struct device *dev, struct device_attribute *attr,
			  char *buf);
#define USAGE_ATTR(n) static DEVICE_ATTR(n, 0444, usage_show, NULL)
USAGE_ATTR(gpu_busy_percent);
USAGE_ATTR(gpu_busy_time_ns);
USAGE_ATTR(gpu_idle_time_ns);
USAGE_ATTR(gpu_jobs_submitted);
USAGE_ATTR(gpu_jobs_completed);
USAGE_ATTR(gpu_time_ns);

static ssize_t usage_show(struct device *dev, struct device_attribute *attr,
			  char *buf)
{
	struct panfrost_device *pfdev = dev_get_drvdata(dev);
	struct panfrost_usage *u = &pfdev->usage;
	unsigned long flags;
	u64 busy, idle, value;

	spin_lock_irqsave(&u->lock, flags);
	usage_update(u, ktime_get_ns());
	busy = u->busy;
	idle = u->idle;
	if (attr == &dev_attr_gpu_busy_time_ns)
		value = busy;
	else if (attr == &dev_attr_gpu_idle_time_ns)
		value = idle;
	else if (attr == &dev_attr_gpu_jobs_submitted)
		value = u->submitted;
	else if (attr == &dev_attr_gpu_jobs_completed)
		value = u->completed;
	else
		value = u->percent;
	spin_unlock_irqrestore(&u->lock, flags);
	/* Atomic busy/idle snapshot for independent interval samplers. */
	if (attr == &dev_attr_gpu_time_ns)
		return scnprintf(buf, PAGE_SIZE, "%llu %llu\n", busy, idle);
	return scnprintf(buf, PAGE_SIZE, "%llu\n", value);
}

static struct attribute *usage_attrs[] = {
	&dev_attr_gpu_busy_percent.attr,
	&dev_attr_gpu_busy_time_ns.attr,
	&dev_attr_gpu_idle_time_ns.attr,
	&dev_attr_gpu_jobs_submitted.attr,
	&dev_attr_gpu_jobs_completed.attr,
	&dev_attr_gpu_time_ns.attr,
	NULL,
};
static const struct attribute_group usage_group = { .attrs = usage_attrs };
const struct attribute_group *panfrost_usage_groups[] = { &usage_group, NULL };
