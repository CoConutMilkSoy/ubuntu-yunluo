/* SPDX-License-Identifier: GPL-3.0-only */
/* BusyBox reboot -f cannot pass a reboot reason to syscon-reboot-mode. */
#include <asm/unistd.h>
#include <linux/reboot.h>

	.text
	.global _start
_start:
	ldr	w0, =LINUX_REBOOT_MAGIC1
	ldr	w1, =LINUX_REBOOT_MAGIC2
	ldr	w2, =LINUX_REBOOT_CMD_RESTART2
	adr	x3, mode
	mov	w8, #__NR_reboot
	svc	#0
	/* Only reached if reboot(2) failed. */
	mov	w0, #1
	mov	w8, #__NR_exit
	svc	#0
mode:
	.asciz	"bootloader"
