// SPDX-License-Identifier: GPL-2.0
/* Scheduler occupancy, not shader core utilization. One in-flight job per JS. */
#include <linux/device.h>
#include <linux/ktime.h>
#include <linux/math64.h>
#include <linux/thermal.h>
#include <linux/power_supply.h>
#include <linux/workqueue.h>
#include <gpufreq_v2.h>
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

/* MT6789 production segment, working indices (not signed-table indices).
 * Never change voltage, force an OPP, or override a GPU PPM limit.
 */
#define YUN_LOW 37
#define YUN_HIGH 0
#define YUN_PERIOD_MS 250

static bool yun_thermal_ok(struct panfrost_usage *u)
{
	static const char * const names[] = { "soc_max", "gpu1", "gpu2" };
	struct power_supply *bat;
	union power_supply_propval t;
	int i, temp, ret;

	for (i = 0; i < ARRAY_SIZE(names); i++) {
		struct thermal_zone_device *tz;

		tz = thermal_zone_get_zone_by_name(names[i]);
		if (IS_ERR_OR_NULL(tz) || thermal_zone_get_temp(tz, &temp) ||
		    temp <= 0 || temp >= (u->hot ? 60000 : 65000))
			goto throttle;
	}
	bat = power_supply_get_by_name("battery");
	if (!bat)
		goto throttle;
	ret = power_supply_get_property(bat, POWER_SUPPLY_PROP_TEMP, &t);
	power_supply_put(bat);
	if (ret || t.intval <= 0 || t.intval >= (u->hot ? 380 : 400))
		goto throttle;
	u->hot = false;
	return true;
throttle:
	u->hot = true;
	return false;
}

static bool yun_table_ok(void)
{
	return gpufreq_get_opp_num(TARGET_GPU) == YUN_LOW + 1 &&
		gpufreq_get_freq_by_idx(TARGET_GPU, YUN_LOW) == 390000 &&
		gpufreq_get_freq_by_idx(TARGET_GPU, YUN_HIGH) == 1003000;
}

/* Increasing OPP index reduces frequency. Hold near 75% occupancy and
 * request at most four steps up per tick. Select only vendor table entries.
 */
static int yun_target(int idx, unsigned int load)
{
	if (load < 10)
		return YUN_LOW;
	if (load >= 90)
		return max(idx - 4, YUN_HIGH);
	if (load >= 80)
		return max(idx - 1, YUN_HIGH);
	if (load < 45)
		return min(idx + 4, YUN_LOW);
	if (load < 65)
		return min(idx + 1, YUN_LOW);
	return idx;
}

static void yun_dvfs_work(struct work_struct *work)
{
	struct panfrost_usage *u = container_of(to_delayed_work(work),
					       struct panfrost_usage, dvfs_work);
	struct panfrost_device *pfdev = container_of(u, struct panfrost_device,
						    usage);
	unsigned long flags;
	u64 now, elapsed, busy;
	int idx, target = YUN_LOW, ret;

	spin_lock_irqsave(&u->lock, flags);
	now = ktime_get_ns();
	usage_update(u, now);
	elapsed = now - u->sample_time;
	busy = u->busy - u->sample_busy;
	u->sample_time = now;
	u->sample_busy = u->busy;
	spin_unlock_irqrestore(&u->lock, flags);

	if (gpufreq_get_power_state() != POWER_ON ||
	    gpufreq_get_dvfs_state() != DVFS_FREE || !yun_table_ok())
		goto again;
	idx = gpufreq_get_cur_oppidx(TARGET_GPU);
	if (idx < 0 || idx > YUN_LOW)
		goto again;
	if (!u->failed && busy && busy <= elapsed && elapsed <= NSEC_PER_SEC &&
	    !atomic_read(&pfdev->reset.pending) && yun_thermal_ok(u))
		target = yun_target(idx, div64_u64(busy * 100, elapsed));
	if (target != idx) {
		ret = gpufreq_commit(TARGET_GPU, target);
		if (ret < 0) {
			u->failed = true;
			dev_warn_ratelimited(pfdev->dev,
				"GPUFreq OPP %d failed: %d; inhibit boost\n",
				target, ret);
		}
	}
again:
	queue_delayed_work(system_freezable_wq, &u->dvfs_work,
			   msecs_to_jiffies(YUN_PERIOD_MS));
}

void panfrost_dvfs_start(struct panfrost_device *pfdev)
{
	struct panfrost_usage *u = &pfdev->usage;

	u->sample_time = u->start;
	INIT_DELAYED_WORK(&u->dvfs_work, yun_dvfs_work);
	queue_delayed_work(system_freezable_wq, &u->dvfs_work,
			   msecs_to_jiffies(YUN_PERIOD_MS));
}

void panfrost_dvfs_stop(struct panfrost_device *pfdev)
{
	cancel_delayed_work_sync(&pfdev->usage.dvfs_work);
	if (gpufreq_get_power_state() == POWER_ON &&
	    gpufreq_get_dvfs_state() == DVFS_FREE && yun_table_ok())
		gpufreq_commit(TARGET_GPU, YUN_LOW);
}

static ssize_t gpu_freq_khz_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "%u\n", gpufreq_get_cur_freq(TARGET_GPU));
}
static DEVICE_ATTR_RO(gpu_freq_khz);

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
	&dev_attr_gpu_freq_khz.attr,
	NULL,
};
static const struct attribute_group usage_group = { .attrs = usage_attrs };
const struct attribute_group *panfrost_usage_groups[] = { &usage_group, NULL };
