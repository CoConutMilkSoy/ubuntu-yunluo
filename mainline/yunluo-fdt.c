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

/* The separate atag,videolfb-lcmname can be a stale reference-board name.
 * The L83 5.10 display driver consumes tag_videolfb.lcmname at byte 20.
 * Never use a loader-supplied string as a firmware path.
 */
static int __init select_touch_fw(const void *src, int chosen, void *dst)
{
	static const char panel36[] = "l83_36_02_0a_cphy_vdo_lcm_drv";
	static const char panel44b[] = "l83_44_02_0b_cphy_vdo_lcm_drv";
	static const char panel44c[] = "l83_44_02_0c_cphy_vdo_lcm_drv";
	const char *tag, *panel, *fw;
	int len, node;

	node = fdt_node_offset_by_compatible(dst, -1, "novatek,nt36523");
	if (node < 0)
		return node == -FDT_ERR_NOTFOUND ? 0 : node;
	tag = fdt_getprop(src, chosen, "atag,videolfb", &len);
	if (!tag || len < 20 + (int)sizeof(panel36))
		return 0;
	panel = tag + 20;
	if (!memcmp(panel, panel36, sizeof(panel36)))
		fw = "novatek_nt36523_L83_fw01.bin";
	else if (!memcmp(panel, panel44b, sizeof(panel44b)) ||
		 !memcmp(panel, panel44c, sizeof(panel44c)))
		fw = "novatek_nt36523_L83_fw02.bin";
	else
		return 0;
	TRY(fdt_setprop_string(dst, node, "firmware-name", fw));
	return fdt_setprop_string(dst, node, "status", "okay");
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
	/* LK owns the panel until a native DSI driver takes over. */
	TRY(fdt_setprop_u32(dst, node, "width-mm", 139));
	TRY(fdt_setprop_u32(dst, node, "height-mm", 231));
	TRY(fdt_setprop_u32(dst, node, "width", 1200));
	TRY(fdt_setprop_u32(dst, node, "height", height));
	TRY(fdt_setprop_u32(dst, node, "stride", stride));
	/* LK leaves OVL per-pixel alpha enabled. The X byte supplied by
	 * GBM may be zero. Request the sysfb XRGB -> opaque ARGB blit. */
	TRY(fdt_setprop_string(dst, node, "format", "a8r8g8b8"));
	TRY(select_touch_fw(src, chosen, dst));
	/* Keep the firmware display for unrecognised panels and RAM tests. */
	node = fdt_node_offset_by_compatible(dst, -1, "novatek,nt36523");
	if (node >= 0 && fdt_getprop(dst, node, "firmware-name", NULL) &&
	    fdt_path_offset(dst, "/soc/display-controller@14006000") >= 0) {
		node = fdt_path_offset(dst, "/soc/panel@14013000");
		TRY(fdt_setprop_string(dst, node, "status", "okay"));
		node = fdt_path_offset(dst, "/soc/display-controller@14006000");
		TRY(fdt_setprop_string(dst, node, "status", "okay"));
		node = fdt_subnode_offset(dst, fdt_path_offset(dst, "/chosen"), name);
		TRY(fdt_setprop_string(dst, node, "status", "disabled"));
	}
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

/* Downstream mtk-devinfo uses word offsets in LK's logical devinfo
 * array. They are not physical eFuse offsets. Import only the LVTS cells. */
static int __init attach_lvts(const void *src, int chosen, void *dst)
{
	const unsigned char *tag;
	unsigned char data[52];
	unsigned int words;
	int len, node;

	node = fdt_node_offset_by_compatible(dst, -1, "mediatek,mt6789-lvts");
	if (node < 0)
		return 0;
	tag = fdt_getprop(src, chosen, "atag,devinfo", &len);
	if (!tag || len < 4 + 0x300)
		return 0;
	words = tag[0] | tag[1] << 8 | tag[2] << 16 | (unsigned int)tag[3] << 24;
	if (words < 0x300 / 4 || words > (unsigned int)(len - 4) / 4)
		return 0;
	memcpy(data, tag + 4 + 0x1b4, 44);
	memcpy(data + 44, tag + 4 + 0x2f8, 8);
	TRY(fdt_setprop(dst, node, "mediatek,lvts-calibration", data, sizeof(data)));
	return fdt_setprop_string(dst, node, "status", "okay");
}

/* MT6789 5.10 reads the segment byte at logical devinfo offset 0x78. */
static int __init attach_gpu_bin(const void *src, int chosen, void *dst)
{
	const unsigned char *tag;
	int len, node;

	node = fdt_node_offset_by_compatible(dst, -1, "mediatek,mt6789-mali");
	if (node < 0)
		return 0;
	tag = fdt_getprop(src, chosen, "atag,devinfo", &len);
	if (!tag || len < 4 + 0x7c || tag[0] < 31 || tag[1] || tag[2] || tag[3] ||
	    tag[0] > (len - 4) / 4 || tag[4 + 0x78] != 1)
		return 0;
	return fdt_setprop_empty(dst, node, "mediatek,mt6789-production");
}

/* Forward only the three sanitized fuel-gauge values from LK. */
static int __init attach_gauge(const void *src, void *dst)
{
	static const char * const names[] = { "fg_swocv_v", "fg_swocv_i", "shutdown_time" };
	int sn, dn, len, i;

	dn = fdt_node_offset_by_compatible(dst, -1, "mediatek,mt6358-gauge");
	if (dn < 0)
		return 0;
	sn = fdt_node_offset_by_compatible(src, -1, "mediatek,mt6358-gauge");
	if (sn < 0)
		return 0;
	for (i = 0; i < 3; i++) {
		const fdt32_t *value = fdt_getprop(src, sn, names[i], &len);
		uint32_t v;

		if (!value || len != 4)
			continue;
		v = fdt32_ld(value);
		if ((!i && (v < 25000 || v > 46000)) ||
		    (i == 1 && v > 100000 && v < 0xfffe7960U) ||
		    (i == 2 && v > 0x7fffffff))
			continue;
		TRY(fdt_setprop_u32(dst, dn, names[i], v));
	}
	return 0;
}

/* LK has already carved out and protected these two physical ranges.
 * Never substitute freshly allocated RAM for the firmware or DMA pool. */
static int __init attach_radio(const void *src, void *dst)
{
	const char *wifi = "/soc/wifi@18000000", *conn = "/soc/consys@18002000";
	int node, pool, emi, len;
	const fdt32_t *ref;
	uint32_t id;

	if (fdt_path_offset(dst, wifi) < 0 || fdt_path_offset(dst, conn) < 0)
		return 0;
	node = fdt_path_offset(src, wifi);
	if (node < 0)
		return 0;
	ref = fdt_getprop(src, node, "memory-region", &len);
	if (!ref || len != 4)
		return 0;
	pool = fdt_node_offset_by_phandle(src, fdt32_ld(ref));
	emi = fdt_node_offset_by_compatible(src, -1, "mediatek,consys_emi_reserved");
	if (pool < 0 || emi < 0 || fdt_node_check_compatible(src, pool, "shared-dma-pool"))
		return 0;
	for (int i = 0; i < 2; i++) {
		int n = i ? pool : emi;
		const fdt64_t *reg = fdt_getprop(src, n, "reg", &len);

		if (!reg || len != 16 || !fdt_getprop(src, n, "no-map", NULL) ||
		    fdt_parent_offset(src, n) != fdt_path_offset(src, "/reserved-memory") ||
		    fdt64_ld(reg) != (i ? 0xbf000000 : 0x7d000000) ||
		    fdt64_ld(reg + 1) != (i ? 0x600000 : 0x500000))
			return 0;
	}
	for (int i = 0; i < 2; i++) {
		node = fdt_path_offset(dst, i ? "/reserved-memory/reserved@bf000000" :
					       "/reserved-memory/reserved@7d000000");
		TRY(node);
		TRY(fdt_generate_phandle(dst, &id));
		TRY(fdt_setprop_u32(dst, node, "phandle", id));
		TRY(fdt_setprop_string(dst, node, "compatible",
				       i ? "shared-dma-pool" : "mediatek,consys_emi_reserved"));
		node = fdt_path_offset(dst, i ? wifi : conn);
		TRY(node);
		TRY(fdt_setprop_u32(dst, node, "memory-region", id));
		TRY(fdt_setprop_string(dst, node, "status", "okay"));
	}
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
	TRY(attach_radio(src, dst));
	TRY(attach_lvts(src, chosen, dst));
	TRY(attach_gauge(src, dst));
	TRY(attach_gpu_bin(src, chosen, dst));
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
