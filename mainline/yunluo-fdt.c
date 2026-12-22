// SPDX-License-Identifier: GPL-2.0-only
/*
 * Translate the LK boot handoff, not the vendor device drivers. Build a
 * complete tree in scratch space before touching the bootloader's FDT.
 * The same conversion is exercised with host libfdt before a device test.
 */
#ifdef __KERNEL__
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/io.h>
#include <linux/unaligned.h>
#include <asm/early_ioremap.h>
#include <asm/memory.h>
#include <linux/libfdt.h>
#include <linux/sizes.h>
#include "yunluo-fdt.h"
#else
#include <stdio.h>
#include <string.h>
#include <libfdt.h>
#define __init
#endif

#define TRY(expr) do { int err_ = (expr); if (err_ < 0) return err_; } while (0)

static int __init copy_prop(const void *src, int sn, void *dst, int dn,
			     const char *key, int required)
{
	int len;
	const void *val = fdt_getprop(src, sn, key, &len);

	if (!val)
		return !required && len == -FDT_ERR_NOTFOUND ? 0 : len;
	return fdt_setprop(dst, dn, key, val, len);
}

static int __init add_region(void *dst, const char *kind, uint64_t base,
			     uint64_t size, int nomap)
{
	fdt64_t reg[] = { cpu_to_fdt64(base), cpu_to_fdt64(size) };
	int parent = fdt_path_offset(dst, "/reserved-memory"), node;
	char name[64];

	snprintf(name, sizeof(name), "%s@%llx", kind, (unsigned long long)base);
	node = fdt_add_subnode(dst, parent, name);
	TRY(node);
	TRY(fdt_setprop(dst, node, "reg", reg, sizeof(reg)));
	if (nomap)
		TRY(fdt_setprop_empty(dst, node, "no-map"));
	return node;
}

static int __init add_console(void *dst, uint64_t start)
{
	int node;

	/*
	 * 5.10 uses 143 4K records followed by a 256K console. Upstream
	 * orders pmsg/ftrace differently. Do not touch either of them or
	 * the existing kernel crash records.
	 */
	TRY(add_region(dst, "reserved", start, 0x8f000, 1));
	node = add_region(dst, "ramoops", start + 0x8f000, 0x40000, 1);
	TRY(node);
	TRY(fdt_setprop_string(dst, node, "compatible", "ramoops"));
	TRY(fdt_setprop_u32(dst, node, "console-size", 0x40000));
	TRY(add_region(dst, "reserved", start + 0xcf000, 0x11000, 1));
	return 0;
}

static int __init add_display(const void *src, void *dst, uint64_t base,
			      uint64_t size)
{
	/* L83's LK aligns each 32-bit scanline to 32 pixels. */
	const uint32_t stride = 1216 * 4, height = 2000;
	const uint64_t bytes = (uint64_t)stride * height;
	fdt64_t reg[] = { cpu_to_fdt64(base), cpu_to_fdt64(bytes) };
	int node, len, chosen = fdt_path_offset(src, "/chosen");
	const fdt32_t *lo, *hi, *vram, *present;
	char name[48];

	present = fdt_getprop(src, chosen, "atag,videolfb-islcmfound", &len);
	if (!present || len != 4 || fdt32_ld(present) != 1)
		return 0;
	lo = fdt_getprop(src, chosen, "atag,videolfb-fb_base_l", &len);
	if (!lo || len != 4 || fdt32_ld(lo) != (uint32_t)base)
		return 0;
	hi = fdt_getprop(src, chosen, "atag,videolfb-fb_base_h", &len);
	if (!hi || len != 4 || fdt32_ld(hi) != base >> 32)
		return 0;
	vram = fdt_getprop(src, chosen, "atag,videolfb-vramSize", &len);
	if (!vram || len != 4 || fdt32_ld(vram) < bytes || fdt32_ld(vram) > size)
		return 0;

	snprintf(name, sizeof(name), "framebuffer@%llx", (unsigned long long)base);
	node = fdt_add_subnode(dst, fdt_path_offset(dst, "/chosen"), name);
	TRY(node);
	TRY(fdt_setprop_string(dst, node, "compatible", "simple-framebuffer"));
	TRY(fdt_setprop(dst, node, "reg", reg, sizeof(reg)));
	TRY(fdt_setprop_u32(dst, node, "width", 1200));
	TRY(fdt_setprop_u32(dst, node, "height", height));
	TRY(fdt_setprop_u32(dst, node, "stride", stride));
	TRY(fdt_setprop_string(dst, node, "format", "x8r8g8b8"));
	return 0;
}

#define DRAM_START 0x40000000ULL
#define DRAM_END   0x140000000ULL

static int __init read_address(const void *src, int node, const char *key,
			       uint64_t *value)
{
	int len;
	const void *p = fdt_getprop(src, node, key, &len);

	if (p && len == 4)
		*value = fdt32_ld(p);
	else if (p && len == 8)
		*value = fdt64_ld(p);
	else
		return -FDT_ERR_BADVALUE;
	return 0;
}

static int __init copy_regions(const void *src, void *dst,
				uint64_t rd_start, uint64_t rd_end)
{
	static const char * const protected[] = {
		"mediatek,BL31-reserved", "mediatek,tee-reserved",
		"mediatek,SCP-reserved", "mediatek,SSPM-reserved",
		"mediatek,MCUPM-reserved", "mediatek,gz",
	};
	unsigned int i, found = 0;
	int parent = fdt_path_offset(src, "/reserved-memory");
	int node, rc;
	uint64_t start, size;

	if (parent < 0 || fdt_address_cells(src, parent) != 2 ||
	    fdt_size_cells(src, parent) != 2)
		return -FDT_ERR_BADNCELLS;

	fdt_for_each_subnode(node, src, parent) {
		int len, nomap = !!fdt_getprop(src, node, "no-map", NULL);
		const fdt64_t *reg = fdt_getprop(src, node, "reg", &len);

		if (!reg) {
			/* SSMR requests a dynamic CMA allocation, not an LK range. */
			if (len != -FDT_ERR_NOTFOUND ||
			    !fdt_getprop(src, node, "size", NULL) ||
			    !fdt_getprop(src, node, "reusable", NULL) ||
			    fdt_node_check_compatible(src, node, "shared-dma-pool"))
				return -FDT_ERR_BADVALUE;
			continue;
		}
		if (len != 16)
			return -FDT_ERR_BADVALUE;
		start = fdt64_ld(reg);
		size = fdt64_ld(reg + 1);
		if (!size || start < DRAM_START || start >= DRAM_END ||
		    size > DRAM_END - start ||
		    (start < rd_end && start + size > rd_start))
			return -FDT_ERR_BADVALUE;

		for (i = 0; i < sizeof(protected) / sizeof(protected[0]); i++) {
			if (!fdt_node_check_compatible(src, node, protected[i])) {
				if (!nomap || (found & (1U << i)))
					return -FDT_ERR_BADVALUE;
				found |= 1U << i;
			}
		}
		if (!fdt_node_check_compatible(src, node, "mediatek,pstore") &&
		    start == 0x48090000 && size == 0xe0000 && nomap) {
			TRY(add_console(dst, start));
		} else if (!fdt_node_check_compatible(src, node, "mediatek,framebuffer")) {
			/* Keep this RAM out of the linear mapping before ioremap_wc. */
			TRY(add_region(dst, "framebuffer", start, size, 1));
			TRY(add_display(src, dst, start, size));
		} else {
			TRY(add_region(dst, "reserved", start, size, nomap));
		}
	}
	if (node != -FDT_ERR_NOTFOUND)
		return node;
	if (found != (1U << (sizeof(protected) / sizeof(protected[0]))) - 1)
		return -FDT_ERR_BADVALUE;

	rc = fdt_num_mem_rsv(src);
	TRY(rc);
	for (node = 0; node < rc; node++) {
		TRY(fdt_get_mem_rsv(src, node, &start, &size));
		TRY(fdt_add_mem_rsv(dst, start, size));
	}
	return 0;
}

/* Zero means a different platform (including QEMU virt). */
static int __init translate(const void *src, const void *board, void *dst, int cap)
{
	int mem, chosen, out, len;
	uint64_t rd_start, rd_end;
	const fdt64_t *reg;
	const char *model;

	TRY(fdt_check_header(src));
	if (fdt_node_check_compatible(src, 0, "mediatek,MT6789"))
		return 0;
	model = fdt_getprop(src, 0, "model", &len);
	if (!model || len != sizeof("MT8781V/NA") ||
	    memcmp(model, "MT8781V/NA", len) ||
	    fdt_path_offset(src, "/gpio-keys/hall_key") < 0 ||
	    fdt_node_offset_by_compatible(src, -1, "l83_36_02_0a_cphy_vdo,lcm") < 0)
		return -FDT_ERR_BADVALUE;
	if (fdt_address_cells(src, 0) != 2 || fdt_size_cells(src, 0) != 2)
		return -FDT_ERR_BADNCELLS;
	TRY(fdt_open_into(board, dst, cap));
	mem = fdt_path_offset(src, "/memory");
	reg = fdt_getprop(src, mem, "reg", &len);
	if (!reg || len != 16 || fdt64_ld(reg) != DRAM_START ||
	    fdt64_ld(reg + 1) != DRAM_END - DRAM_START)
		return -FDT_ERR_BADVALUE;
	out = fdt_path_offset(dst, "/memory@40000000");
	TRY(fdt_setprop(dst, out, "reg", reg, len));
	TRY(copy_prop(src, mem, dst, out, "linux,usable-memory", 0));

	chosen = fdt_path_offset(src, "/chosen");
	TRY(read_address(src, chosen, "linux,initrd-start", &rd_start));
	TRY(read_address(src, chosen, "linux,initrd-end", &rd_end));
	if (rd_start < DRAM_START || rd_start >= rd_end || rd_end > DRAM_END)
		return -FDT_ERR_BADVALUE;
	out = fdt_path_offset(dst, "/chosen");
	TRY(copy_prop(src, chosen, dst, out, "linux,initrd-start", 1));
	TRY(copy_prop(src, chosen, dst, out, "linux,initrd-end", 1));
	TRY(copy_prop(src, chosen, dst, out, "linux,usable-memory-range", 0));
	TRY(copy_prop(src, chosen, dst, out, "rng-seed", 0));
	TRY(copy_prop(src, chosen, dst, out, "kaslr-seed", 0));
	TRY(copy_regions(src, dst, rd_start, rd_end));
	TRY(fdt_pack(dst));
	return fdt_totalsize(dst);
}

#ifdef __KERNEL__
/*
 * LK can restore an older SYS_PSTORE_RAW over DRAM at the following boot.
 * Also publish the static printk ring via the MT6789 preloader's log_store
 * ABI. This is a little-endian vendor tag, not a pair of DT cells. Do not
 * change boot counters or the firmware's policy for saving logs.
 */
static void __init publish_printk(const void *src)
{
	const void *tag;
	void __iomem *header;
	phys_addr_t addr = __pa(log_buf_addr_get());
	u32 size = log_buf_len_get();
	int chosen = fdt_path_offset(src, "/chosen"), len;

	tag = fdt_getprop(src, chosen, "log_store", &len);
	if (!tag || len != 8 || get_unaligned_le32(tag) != 0x11df00 ||
	    get_unaligned_le32(tag + 4) != 0x100)
		return;
	if (!size || size > SZ_512K || addr < DRAM_START ||
	    addr + size > 0x47c80000)
		return;

	header = early_ioremap(0x11df00, 0x100);
	if (!header)
		return;
	/* sram_log_header.sig and its embedded dram_buf_header.sig */
	if (readl(header) == 0xabcd1234 && readl(header + 0x0c) == 0x5678ef90) {
		writel(lower_32_bits(addr), header + 0x24);
		writel(size, header + 0x28);
		writel(readl(header + 0x10) | BIT(10), header + 0x10);
		pr_info("yunluo: registered printk ring with MT6789 log_store\n");
	}
	early_iounmap(header, 0x100);
}

extern const unsigned char __dtb_yunluo_begin[];
static unsigned char work[SZ_64K] __initdata __aligned(8);

int __init yunluo_fdt_fixup(void *fdt, int size)
{
	int len = translate(fdt, __dtb_yunluo_begin, work, sizeof(work));

	if (len <= 0)
		return len;
	if (len > size)
		return -FDT_ERR_NOSPACE;
	publish_printk(fdt);
	memcpy(fdt, work, len);
	pr_info("yunluo: imported LK memory and initrd into the MT6789 board tree\n");
	return 0;
}
#endif
