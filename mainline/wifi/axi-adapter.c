// SPDX-License-Identifier: GPL-2.0-only
/* WMT diagnostics for the integrated AXI radio. */
#include <linux/module.h>
#include <linux/sched/debug.h>
#include <linux/sched/signal.h>
#include "connectivity_build_in_adapter.h"

void connectivity_export_show_stack(struct task_struct *tsk, unsigned long *sp)
{
	sched_show_task(tsk ?: current);
}
EXPORT_SYMBOL_GPL(connectivity_export_show_stack);

void connectivity_export_dump_thread_state(const char *name)
{
	struct task_struct *p, *t;

	rcu_read_lock();
	for_each_process_thread(p, t) {
		char comm[TASK_COMM_LEN];

		get_task_comm(comm, t);
		if (!strcmp(name, comm))
			sched_show_task(t);
	}
	rcu_read_unlock();
}
EXPORT_SYMBOL_GPL(connectivity_export_dump_thread_state);

/* The vendor WMT module also links an unused discrete SDIO transport.
 * Its private MMC entry point isn't exported by mainline. */
int connectivity_export_mmc_io_rw_direct(struct mmc_card *card, int write,
					 unsigned int fn, unsigned int addr,
					 u8 in, u8 *out)
{
	return -EOPNOTSUPP;
}
EXPORT_SYMBOL_GPL(connectivity_export_mmc_io_rw_direct);
MODULE_LICENSE("GPL");
