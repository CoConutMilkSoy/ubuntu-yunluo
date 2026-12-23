// SPDX-License-Identifier: GPL-2.0
#include <linux/module.h>
#include <linux/cpufreq.h>
#include <linux/thermal.h>
#include <linux/workqueue.h>
#include "policy.h"
static struct cpufreq_policy *pol[2];
static struct freq_qos_request req[2];
static int level = -1, last_mc, read_error, qos_error;
static unsigned int samples;
module_param(level,int,0444);
module_param(last_mc,int,0444);
module_param(read_error,int,0444);
module_param(qos_error,int,0444);
module_param(samples,uint,0444);
static const int limit[][2] = {
 {FREQ_QOS_MAX_DEFAULT_VALUE,FREQ_QOS_MAX_DEFAULT_VALUE},
 {1900000,2100000},{1400000,1500000},{500000,725000}
};
static void poll_soc(struct work_struct *w);
static DECLARE_DELAYED_WORK(work,poll_soc);
#ifdef YUNLUO_LVTS
static int read_soc_max(int *result)
{
	static const char * const names[] = {
		"cpu-little1", "cpu-little2", "cpu-little3", "cpu-little4",
		"cpu-big1", "cpu-big2", "cpu-big3", "cpu-big4",
		"gpu2", "gpu1", "soc1", "soc2", "md",
	};
	int i, temp, err;

	*result = INT_MIN;
	for (i = 0; i < ARRAY_SIZE(names); i++) {
		struct thermal_zone_device *tz = thermal_zone_get_zone_by_name(names[i]);

		if (IS_ERR_OR_NULL(tz))
			return -ENODEV;
		err = thermal_zone_get_temp(tz, &temp);
		if (err || temp < -20000 || temp > 150000)
			return err ?: -ERANGE;
		*result = max(*result, temp);
	}
	return 0;
}
#else
static int read_soc_max(int *result)
{
	struct thermal_zone_device *tz = thermal_zone_get_zone_by_name("soc_max");

	return IS_ERR_OR_NULL(tz) ? -ENODEV : thermal_zone_get_temp(tz, result);
}
#endif

static void poll_soc(struct work_struct *w)
{
 int t=0,err,i,n,rc,failed=0;
 err=read_soc_max(&t);
 n=next_level(level,err,t);
 if (n!=level || qos_error) {
  for (i=0;i<2;i++) {
   rc=freq_qos_update_request(&req[i],limit[n][i]);
   if (rc<0) failed=rc;
  }
  pr_info_ratelimited("yun_guard: temp=%d error=%d level=%d qos=%d\n",t,err,n,failed);
  WRITE_ONCE(qos_error,failed);
  WRITE_ONCE(level,n);
 }
 WRITE_ONCE(read_error,err); WRITE_ONCE(last_mc,t); WRITE_ONCE(samples,samples+1);
 queue_delayed_work(system_freezable_wq,&work,msecs_to_jiffies(n?250:1000));
}
static void release_caps(void)
{
 int i;
 for(i=0;i<2;i++) {
  if(freq_qos_request_active(&req[i])) freq_qos_remove_request(&req[i]);
  if(pol[i]) cpufreq_cpu_put(pol[i]);
 }
}
static int __init start_guard(void)
{
 int i,rc;
 for(i=0;i<2;i++) {
  pol[i]=cpufreq_cpu_get(i?6:0);
  if(!pol[i] || (i && pol[1]==pol[0])) {rc=-ENODEV;goto fail;}
  rc=freq_qos_add_request(&pol[i]->constraints,&req[i],FREQ_QOS_MAX,limit[3][i]);
  if(rc<0) goto fail;
 }
 queue_delayed_work(system_freezable_wq,&work,0);return 0;
fail:
 release_caps();return rc;
}
static void __exit stop_guard(void)
{
 cancel_delayed_work_sync(&work);release_caps();
}
module_init(start_guard);module_exit(stop_guard);MODULE_LICENSE("GPL");
