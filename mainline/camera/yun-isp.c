// SPDX-License-Identifier: GPL-2.0-only
/* L83 CSI-2 -> SENINF -> CAMSV4 -> DRAM -> ISP6s DIP -> VB2. */
#include <linux/bitfield.h>
#include <linux/cacheflush.h>
#include <linux/delay.h>
#include <linux/interrupt.h>
#include <linux/iommu.h>
#include <linux/iopoll.h>
#include <linux/kthread.h>
#include <linux/module.h>
#include <linux/of_platform.h>
#include <linux/pm_runtime.h>
#include <linux/sizes.h>

#include "redmi-camera.h"
#include "redmi-af.h"
#include "tables.h"

#define SV_MODULE	0x010
#define SV_INT_EN	0x018
#define SV_INT_STATUS	0x01c
#define SV_SW_CTL	0x020
#define SV_ENQUEUE	0x02c
#define SV_TG_MODE	0x130
#define SV_TG_VF	0x134
#define SV_TG_STATE	0x16c
#define SV_IMGO		0x420
#define SV_HEADER	0x804
#define SV_FBC_CTL1	0xa00
#define SV_FBC_CTL2	0xa04
#define SV_DONE		BIT(11)
#define SV_DB_EN	BIT(30)

#define DIP_TDRI	0x004
#define DIP_IMGI	0x200
#define DIP_IMGCI	0x330
#define DIP_IMG3O	0x890
#define DIP_START	0x1000
#define DIP_RESET	0x1004
#define DIP_DONE	0x10a8
#define DIP_CQ_CTL	0x1204
#define DIP_CQ_BASE	0x1208
#define DIP_CQ_SIZE	0x1210
#define DIP_TILES	3
#define DIP_TILE_WORDS	51
#define DIP_TILE_STRIDE	1024
#define DIP_CQ_COUNT	150
#define DIP_CQ_NOOP	0x04004184
#define DIP_CQ_END	0x1c000000
#define DIP_REG_SIZE	0xc000

struct redmi_field {
	u16 offset;
	u32 mask;
};

struct redmi_cq {
	u32 command;
	u32 offset;
};

struct redmi_job {
	struct redmi_cq cq[DIP_CQ_COUNT];
	u32 regs[DIP_REG_SIZE / sizeof(u32)];
	u32 tiles[DIP_TILES][DIP_TILE_WORDS];
	u32 lsc_tiles[DIP_TILES][DIP_TILE_WORDS + 6];
};

#include "preview.h"

struct engine {
	struct device *dev;
	struct device *larb;
	struct clk_bulk_data *clks;
	int num;
	void __iomem *base;
	void __iomem *seninf, *phy;
	int irq;
	struct completion done;
};

struct saved_reg {
	void __iomem *addr;
	u32 val;
};

enum scratch { RAW0, RAW1, HEADER, REGS, CQ, TDR, SHADING, NUM_BUFS };

static const size_t lengths[] = { SZ_2M, SZ_2M, SZ_4K, SZ_64K, SZ_16K, SZ_64K, SZ_32K };

struct redmi_hw {
	struct engine *sv, *dip;
	struct sg_table *raw[2];
	void *cpu[NUM_BUFS];
	dma_addr_t bus[NUM_BUFS];
	struct saved_reg saved[128];
	unsigned int nsaved;
	bool sv_on, dip_on, vf_on, poisoned, shading;
};

static irqreturn_t frame_irq(int irq, void *opaque)
{
	struct engine *sv = opaque;
	u32 status = readl(sv->base + SV_INT_STATUS);

	/* INT_STATUS is read-to-clear. Verify FBC ownership after waking up. */
	if (status & SV_DONE)
		complete(&sv->done);
	return IRQ_HANDLED;
}

static void put_larb(void *dev)
{
	put_device(dev);
}

int redmi_hw_probe(struct platform_device *pdev, bool dip)
{
	struct device *dev = &pdev->dev;
	struct device_node *np;
	struct platform_device *supplier;
	struct engine *e;
	int ret;

	if (!device_iommu_mapped(dev))
		return dev_err_probe(dev, -ENODEV, "missing camera IOMMU\n");
	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(34));
	if (ret)
		return ret;
	e = devm_kzalloc(dev, sizeof(*e), GFP_KERNEL);
	if (!e)
		return -ENOMEM;
	e->dev = dev;
	np = of_parse_phandle(dev->of_node, "mediatek,larbs", 0);
	if (!np)
		return -EINVAL;
	supplier = of_find_device_by_node(np);
	of_node_put(np);
	if (!supplier)
		return -EPROBE_DEFER;
	e->larb = &supplier->dev;
	ret = devm_add_action_or_reset(dev, put_larb, e->larb);
	if (ret)
		return ret;

	e->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(e->base))
		return PTR_ERR(e->base);
	if (!dip) {
		e->seninf = devm_platform_ioremap_resource(pdev, 1);
		if (IS_ERR(e->seninf))
			return PTR_ERR(e->seninf);
		e->phy = devm_platform_ioremap_resource(pdev, 2);
		if (IS_ERR(e->phy))
			return PTR_ERR(e->phy);
		init_completion(&e->done);
		e->irq = platform_get_irq_optional(pdev, 0);
		if (e->irq < 0 && e->irq != -ENXIO)
			return e->irq;
		if (e->irq > 0) {
			ret = devm_request_irq(dev, e->irq, frame_irq, IRQF_NO_AUTOEN,
					       "yunluo-camsv4", e);
			if (ret)
				return ret;
		}
	}
	e->num = devm_clk_bulk_get_all(dev, &e->clks);
	if (e->num < 0)
		return e->num;
	if (e->num != (dip ? 4 : 12))
		return -EINVAL;
	ret = devm_pm_runtime_enable(dev);
	if (!ret)
		platform_set_drvdata(pdev, e);
	return ret;
}

int redmi_hw_bind(struct redmi_camera *cam)
{
	struct redmi_hw *hw;

	if (iommu_get_domain_for_dev(cam->camsv) != iommu_get_domain_for_dev(cam->dip))
		return -EXDEV;
	hw = kzalloc_obj(*hw);
	if (!hw)
		return -ENOMEM;
	hw->sv = dev_get_drvdata(cam->camsv);
	hw->dip = dev_get_drvdata(cam->dip);
	cam->hw = hw;
	return 0;
}

void redmi_hw_unbind(struct redmi_camera *cam)
{
	kfree(cam->hw);
	cam->hw = NULL;
}

static int power_on(struct engine *e)
{
	int ret;

	ret = pm_runtime_resume_and_get(e->dev);
	if (ret < 0)
		return ret;
	ret = clk_bulk_prepare_enable(e->num, e->clks);
	if (ret)
		pm_runtime_put_sync(e->dev);
	return ret;
}

static void power_off(struct engine *e)
{
	clk_bulk_disable_unprepare(e->num, e->clks);
	pm_runtime_put_sync(e->dev);
}

static void raw_to_device(struct redmi_hw *hw, unsigned int index)
{
	flush_kernel_vmap_range(hw->cpu[index], lengths[index]);
	dma_sync_sgtable_for_device(hw->sv->dev, hw->raw[index], DMA_BIDIRECTIONAL);
}

static int alloc_buffers(struct redmi_hw *hw)
{
	struct device *dev = hw->sv->dev;
	unsigned int i;

	for (i = 0; i < NUM_BUFS; i++) {
		/* CAMSV writes and DIP reads the same IOVA. Map only the two
		 * Bayer planes cacheably: 3A samples many small neighbours in
		 * each line. CQ, headers and register shadows stay coherent.
		 */
		if (i <= RAW1) {
			struct sg_table *sgt;

			sgt = dma_alloc_noncontiguous(dev, lengths[i], DMA_BIDIRECTIONAL,
						      GFP_KERNEL, 0);
			if (!sgt)
				return -ENOMEM;
			hw->raw[i] = sgt;
			hw->bus[i] = sg_dma_address(sgt->sgl);
			hw->cpu[i] = dma_vmap_noncontiguous(dev, lengths[i], sgt);
			if (hw->cpu[i])
				raw_to_device(hw, i);
		} else {
			hw->cpu[i] = dma_alloc_coherent(dev, lengths[i], &hw->bus[i], GFP_KERNEL);
		}
		if (!hw->cpu[i])
			return -ENOMEM;
		if (!redmi_dma_valid(hw->bus[i], lengths[i]))
			return dev_err_probe(dev, -ERANGE, "DMA bank for %pad\n", &hw->bus[i]);
	}
	return 0;
}

static void free_buffers(struct redmi_hw *hw)
{
	unsigned int i;

	for (i = 0; i < NUM_BUFS; i++) {
		if (i <= RAW1) {
			if (hw->cpu[i])
				dma_vunmap_noncontiguous(hw->sv->dev, hw->cpu[i]);
			if (hw->raw[i])
				dma_free_noncontiguous(hw->sv->dev, lengths[i], hw->raw[i],
						       DMA_BIDIRECTIONAL);
			hw->raw[i] = NULL;
		} else if (hw->cpu[i]) {
			dma_free_coherent(hw->sv->dev, lengths[i], hw->cpu[i], hw->bus[i]);
		}
		hw->cpu[i] = NULL;
	}
}

static void change(struct redmi_hw *hw, void __iomem *addr, u32 mask, u32 bits)
{
	u32 val = readl(addr);

	if (WARN_ON_ONCE(hw->nsaved >= ARRAY_SIZE(hw->saved)))
		return;
	hw->saved[hw->nsaved++] = (struct saved_reg){ addr, val };
	writel((val & ~mask) | bits, addr);
}

static void restore(struct redmi_hw *hw)
{
	while (hw->nsaved) {
		struct saved_reg *s = &hw->saved[--hw->nsaved];

		writel(s->val, s->addr);
	}
}

static void receiver(struct redmi_hw *hw, unsigned int slot)
{
	struct engine *sv = hw->sv;
	void __iomem *phy = sv->phy + slot * 0x4000;
	void __iomem *digital = phy + 0x2000;
	void __iomem *s = sv->seninf;
	void __iomem *rx = s + slot * 0x2000;
	int i;

	/* The rear port uses four lanes. The front port uses two. */
	for (i = 0; i < 2; i++) {
		void __iomem *a = phy + i * 0x1000;

		change(hw, a + 4, 0x70f77, 0x20844);
		change(hw, a + 8, 0x77031f1f, 0x44001010);
		change(hw, a + 0x14, 0xff7f, 0x77);
		change(hw, a + 0x24, 0xffff0000, 0x30030000);
		change(hw, a + 0xf0, 0x30000, 0x20000);
		change(hw, a + 12, 0x1f1f, 0x1010);
		change(hw, a + 16, 0x1f1f, 0x1010);
		change(hw, a, 0x600000, 0);
		change(hw, a + 24, 0x3f3f3f3f, 0x90909);
		change(hw, a + 28, 0x3f3f3f3f, 0x90909);
	}
	for (i = 0; i < 4; i++)
		change(hw, digital + 0x20 + 4 * i, 0x20ffffff, 0x20201702);
	change(hw, digital + 16, 0xff0000, 0);
	change(hw, digital + 20, 0xff0000, 0);
	change(hw, phy + 0x3018, 16, 16);
	change(hw, rx + 0xae0, 0x20000, 0x20000);
	change(hw, rx + 0xa10, 0x100, 0x100);
	change(hw, rx + 0xa04, 1, 0);
	change(hw, rx + 0xa00, U32_MAX, slot ? 3 : 15);
	change(hw, rx + 0xa08, 0x7ff, 0);
	change(hw, rx + 0x210, 1, 1);
	change(hw, rx + 0x200, 1, 1);
	change(hw, s + 0x60 + 4 * slot, 3, 1);
	for (i = 0; i < 2; i++) {
		void __iomem *a = phy + i * 0x1000;

		change(hw, a, 0x707700, i ? 0x700 : 0x4700);
		change(hw, a + 0x14, 0xff7f, 0x45);
		change(hw, a + 0x20, 0x3f0000, 0);
		change(hw, a, 3, 0);
		usleep_range(200, 260);
		change(hw, a, 3, 1);
		usleep_range(30, 60);
		change(hw, a, 3, 3);
		udelay(1);
		change(hw, a + 0x20, 0x3f0000, 0x3f0000);
	}
	change(hw, digital + 4, 0x777707, 0x403102);
	change(hw, digital, 0xf03, 0xf01);
	change(hw, digital + 4, BIT(31), BIT(31));
	/* VC0, RAW10. SENINF mux 0 feeds the CAMSV4 timing generator. */
	change(hw, rx + 0xa20, 0x3f1f31, 0x2b0011);
	change(hw, s + 0x10, 15, slot * 2);
	change(hw, s + 0xd00, 6, 6);
	change(hw, s + 0xd00, 6, 0);
	change(hw, s + 0xd04, 0x30f, 8);
	change(hw, s + 0xd00, 1, 1);
	for (i = 0; i < 4; i++)
		change(hw, s + 0x400 + 4 * i, 0x0f0f0f0f, 0);
	change(hw, s + 0x438, U32_MAX, 0);
	change(hw, s + 0x560, 3, 0);
	change(hw, s + 0x410, 0x1fff, 0x1fff);
}

static void sv_latch(struct redmi_hw *hw)
{
	void __iomem *ctrl = hw->sv->base + SV_MODULE;

	change(hw, ctrl, SV_DB_EN, 0);
	change(hw, ctrl, SV_DB_EN, SV_DB_EN);
}

static int sv_reset(struct redmi_hw *hw)
{
	void __iomem *reg = hw->sv->base + SV_SW_CTL;
	u32 val;
	int ret;

	writel(1, reg);
	ret = readl_poll_timeout(reg, val, (val & 3) == 3, 100, 100000);
	if (!ret)
		writel(4, reg);
	writel(0, reg);
	return ret;
}

static void sv_enqueue(struct redmi_hw *hw, u32 frame)
{
	void __iomem *c = hw->sv->base;

	reinit_completion(&hw->sv->done);
	writel(lower_32_bits(hw->bus[frame & 1]), c + SV_IMGO);
	writel(lower_32_bits(hw->bus[HEADER]), c + SV_HEADER);
	writel(1, c + SV_ENQUEUE);
}

static int sv_setup(struct redmi_hw *hw)
{
	void __iomem *c = hw->sv->base;

	/* CAMSV truncates the two low bits. Use one byte per Bayer site. */
	change(hw, c + SV_MODULE, 4, 4);
	sv_latch(hw);
	change(hw, c + 0x138, U32_MAX, REDMI_WIDTH << 16);
	change(hw, c + 0x13c, U32_MAX, REDMI_HEIGHT << 16);
	change(hw, c + 0x30, 0x8005, 0x8005);
	change(hw, c + 0x5c, 1, 0);
	change(hw, c + 0x58, 0x80, 0);
	change(hw, c + 0x14, U32_MAX, 0);
	change(hw, c + 0x4c, 0x7f, 8);
	change(hw, c + 0x2d0, 0x1f0000, 0xe0000);
	change(hw, c + 0x428, U32_MAX, 0);
	change(hw, c + 0x430, U32_MAX, REDMI_WIDTH - 1);
	change(hw, c + 0x434, U32_MAX, REDMI_HEIGHT - 1);
	change(hw, c + 0x438, U32_MAX, 0x08010000 | REDMI_WIDTH);
	change(hw, c + 0x448, U32_MAX, (REDMI_HEIGHT << 16) | REDMI_WIDTH);
	change(hw, c + 0x43c, U32_MAX, 0x80000080);
	change(hw, c + 0x440, U32_MAX, 0x00400030);
	change(hw, c + 0x444, U32_MAX, 0x00200010);
	change(hw, c + 0x418, 0xe1000000, 0xe1000000);
	change(hw, c + 0x7b0, BIT(31), 0);
	change(hw, c + SV_FBC_CTL1, U32_MAX, 0x800);
	change(hw, c + SV_INT_EN, U32_MAX, SV_DONE);
	change(hw, c + SV_TG_MODE, 0x10001, 0x10001);
	change(hw, c + SV_FBC_CTL1, 0x8000, 0x8000);
	change(hw, c + SV_FBC_CTL1, 0x400, 0x400);
	change(hw, c + SV_MODULE, 0x51, 0x51);
	change(hw, c + 0x800, 1, 1);
	if (readl(c + SV_FBC_CTL2))
		return -EBUSY;
	change(hw, c + SV_IMGO, U32_MAX, lower_32_bits(hw->bus[RAW0]));
	change(hw, c + SV_HEADER, U32_MAX, lower_32_bits(hw->bus[HEADER]));
	readl(c + SV_INT_STATUS);
	sv_enqueue(hw, 0);
	sv_latch(hw);
	return 0;
}

static bool sv_ready(u32 status, u32 sequence)
{
	return FIELD_GET(GENMASK(15, 8), status) != (sequence & 0xff) &&
	       !(status & GENMASK(23, 16));
}

int redmi_hw_wait(struct redmi_camera *cam, u32 sequence)
{
	struct redmi_hw *hw = cam->hw;
	struct engine *sv = hw->sv;
	u32 status;
	int ret;

	/* v34's device tree has no IRQ. On newer trees an interrupt is only
	 * a hint; checking the FBC count keeps both paths safe across wrap.
	 */
	if (sv->irq > 0)
		wait_for_completion_timeout(&sv->done, msecs_to_jiffies(65));
	ret = readl_poll_timeout(sv->base + SV_FBC_CTL2, status,
				 sv_ready(status, sequence) || kthread_should_stop(),
				 1000, 500000);
	if (ret) {
		dev_err(sv->dev, "FBC timeout at %u, status %#x\n", sequence, status);
		return ret;
	}
	if (kthread_should_stop())
		return -EINTR;
	if (FIELD_GET(GENMASK(15, 8), status) != ((sequence + 1) & 0xff))
		return -EIO;
	sv_enqueue(hw, sequence + 1);
	dma_rmb();
	if (sequence == 2)
		return redmi_sensor_check(cam->sensors);
	return 0;
}

static bool dip_idle(void __iomem *d)
{
	return !readl(d + DIP_START) && readl(d + DIP_RESET) == 2 &&
	       !readl(d + 0x1150) && !readl(d + 0x1154) && !readl(d + 0x1158);
}

static int dip_setup(struct redmi_camera *cam)
{
	struct redmi_hw *hw = cam->hw;
	const struct redmi_job *job = jobs[cam->active->path];
	struct redmi_cq *cq = hw->cpu[CQ];
	void __iomem *d = hw->dip->base;
	int i;

	if (readl(d + DIP_START) || readl(d + DIP_RESET) != 2)
		return -EBUSY;
	for (i = 0; i < ARRAY_SIZE(dip_init); i++)
		writel(dip_init[i].val, d + dip_init[i].reg);
	if (!dip_idle(d) || readl(d + DIP_CQ_CTL) != 17 ||
	    readl(d + DIP_CQ_SIZE) != (DIP_CQ_COUNT + 1) * sizeof(*cq))
		return -EIO;
	for (i = 0x1010; i < 0x102c; i += 4)
		if (readl(d + i))
			return -EBUSY;

	/* The destination offsets are built in, never supplied by an IQ file. */
	memcpy(hw->cpu[REGS], job->regs, sizeof(job->regs));
	hw->shading = false;
	for (i = 0; i < DIP_CQ_COUNT; i++) {
		cq[i] = job->cq[i];
		if (!cq[i].command)
			cq[i].command = DIP_CQ_NOOP;
		else
			cq[i].offset += lower_32_bits(hw->bus[REGS]);
	}
	cq[i].command = DIP_CQ_END;
	for (i = 0; i < DIP_TILES; i++)
		memcpy(hw->cpu[TDR] + DIP_TILE_STRIDE * i,
		       job->tiles[i], sizeof(job->tiles[i]));
	return 0;
}

static void init_fields(u32 *dst, const struct redmi_field *fields, size_t count,
			const struct redmi_job *job)
{
	unsigned int i;

	for (i = 0; i < count; i++)
		dst[i] = job->regs[fields[i].offset / 4] & fields[i].mask;
}

void redmi_defaults(struct redmi_camera *cam)
{
	unsigned int slot = cam->active->path;
	const struct redmi_job *job = jobs[slot];
	struct redmi_isp_params *p = &cam->params;
	int i;

	memset(p, 0, sizeof(*p));
	p->settings = (struct redmi_isp_settings) {
		.version = REDMI_ISP_ABI, .stream = cam->stream, .slot = slot,
		.exposure = slot ? 758 : 769, .analogue = 64, .digital = slot ? 1080 : 1096,
		.focus = slot ? 0 : 214, .black = 16,
		.hlr = job->regs[0x23fc / 4],
		.red = slot ? 1038 : 776, .green = 512, .blue = slot ? 1058 : 886,
	};
	for (i = 0; i < 3; i++) {
		const u32 *row = &job->regs[0x3040 / 4 + 2 * i];

		p->ccm[i * 3] = sign_extend32(row[0], 12);
		p->ccm[i * 3 + 1] = sign_extend32(row[0] >> 16, 12);
		p->ccm[i * 3 + 2] = sign_extend32(row[1], 12);
	}
	for (i = 0; i < ARRAY_SIZE(p->gamma); i++)
		p->gamma[i] = job->regs[0x30c0 / 4 + i] & 1023;
	init_fields(p->obc, obc_fields, ARRAY_SIZE(p->obc), job);
	init_fields(p->dm, dm_fields, ARRAY_SIZE(p->dm), job);
	init_fields(p->ynr, ynr_fields, ARRAY_SIZE(p->ynr), job);
	init_fields(p->bpc, bpc_fields, ARRAY_SIZE(p->bpc), job);
	init_fields(p->cnr, cnr_fields, ARRAY_SIZE(p->cnr), job);
	init_fields(p->abf, abf_fields, ARRAY_SIZE(p->abf), job);
	init_fields(p->ccr, ccr_fields, ARRAY_SIZE(p->ccr), job);
	init_fields(p->ee, ee_fields, ARRAY_SIZE(p->ee), job);
	memcpy(p->ynr_lut, &job->regs[0x4300 / 4], sizeof(p->ynr_lut));
}

static bool valid_fields(const u32 *src, const struct redmi_field *fields, size_t count)
{
	unsigned int i;

	for (i = 0; i < count; i++)
		if (src[i] & ~fields[i].mask)
			return false;
	return true;
}

bool redmi_valid_params(const struct redmi_isp_params *p)
{
	const struct redmi_isp_settings *s = &p->settings;
	int i;

	if (s->version != REDMI_ISP_ABI || s->slot > FRONT || !s->stream ||
	    s->exposure < (s->slot ? 6 : 2) || s->exposure > (s->slot ? 2520 : 2532) ||
	    s->analogue < 64 || s->analogue > 1024 || (s->slot && s->analogue % 4) ||
	    (s->hlr & ~0x71f1fU) ||
	    s->digital < 1024 || s->digital > 2560 ||
	    (s->slot ? s->focus != 0 : s->focus < 214 || s->focus > 420) ||
	    s->lsc > 32 || s->black > 63 || s->red < 256 || s->red > 2048 ||
	    s->green < 256 || s->green > 2048 || s->blue < 256 || s->blue > 2048)
		return false;
	for (i = 0; i < ARRAY_SIZE(s->black_delta); i++)
		if (s->black_delta[i] < -16 || s->black_delta[i] > 16)
			return false;
	for (i = 0; i < ARRAY_SIZE(p->ccm); i++)
		if (p->ccm[i] < -4096 || p->ccm[i] > 4095)
			return false;
	for (i = 0; i < ARRAY_SIZE(p->gamma); i++)
		if (p->gamma[i] > 1023 || (i && p->gamma[i] < p->gamma[i - 1]))
			return false;
	for (i = 0; i < ARRAY_SIZE(p->ynr_lut); i++)
		if (p->ynr_lut[i] & 0x80008000)
			return false;
	if (s->lsc)
		for (i = 11; i < ARRAY_SIZE(p->shading); i += 12)
			if (p->shading[i] < 2048 || p->shading[i] > 16384)
				return false;
	return valid_fields(p->obc, obc_fields, ARRAY_SIZE(p->obc)) &&
	       valid_fields(p->dm, dm_fields, ARRAY_SIZE(p->dm)) &&
	       valid_fields(p->ynr, ynr_fields, ARRAY_SIZE(p->ynr)) &&
	       valid_fields(p->bpc, bpc_fields, ARRAY_SIZE(p->bpc)) &&
	       valid_fields(p->cnr, cnr_fields, ARRAY_SIZE(p->cnr)) &&
	       valid_fields(p->abf, abf_fields, ARRAY_SIZE(p->abf)) &&
	       valid_fields(p->ccr, ccr_fields, ARRAY_SIZE(p->ccr)) &&
	       valid_fields(p->ee, ee_fields, ARRAY_SIZE(p->ee));
}

static void set_fields(u32 *regs, const u32 *src, const struct redmi_field *fields,
		       size_t count, const struct redmi_job *job)
{
	unsigned int i;

	for (i = 0; i < count; i++) {
		unsigned int word = fields[i].offset / 4;
		u32 mask = fields[i].mask;

		if (mask)
			regs[word] = (job->regs[word] & ~mask) | (src[i] & mask);
	}
}

static void dip_shading(struct redmi_camera *cam, const struct redmi_job *job)
{
	struct redmi_hw *hw = cam->hw;
	struct redmi_cq *cq = hw->cpu[CQ];
	u32 *regs = hw->cpu[REGS];
	u32 ratio = cam->params.settings.lsc;
	bool on = ratio != 0;
	unsigned int i;

	/* ISP_MGR_LSC D1 uses IMGCI on this DIP. Each Bayer cell contains
	 * 4 x 12 coefficients. Enabling this input changes the TDR layout.
	 */
	if (on) {
		memcpy(hw->cpu[SHADING], cam->params.shading, sizeof(cam->params.shading));
		regs[0x2350 / 4] = regs[0x2360 / 4] = ratio * 0x01010101;
	}
	if (on == hw->shading)
		return;
	hw->shading = on;
	regs[0x1010 / 4] = regs[0x1068 / 4] = job->regs[0x1010 / 4] | (on ? BIT(8) : 0);
	regs[0x1024 / 4] = regs[0x1078 / 4] = job->regs[0x1024 / 4] | (on ? BIT(2) : 0);
	if (on) {
		u32 addr = lower_32_bits(hw->bus[REGS]);

		cq[9] = (struct redmi_cq){ 0x40041334, addr + 0x334 };
		cq[59] = (struct redmi_cq){ 0x400a3340, addr + 0x2340 };
		regs[0x33c / 4] = regs[0x344 / 4] = 14 * 96;
		regs[0x340 / 4] = 14;
		regs[0x2340 / 4] = 0x70400000;
		regs[0x2344 / 4] = (13 << 13) | 58;
		regs[0x2348 / 4] = (13 << 13) | 43;
		regs[0x234c / 4] = (62 << 16) | 53;
	} else {
		cq[9] = cq[59] = (struct redmi_cq){ DIP_CQ_NOOP, 0 };
	}
	for (i = 0; i < DIP_TILES; i++) {
		void *tile = hw->cpu[TDR] + DIP_TILE_STRIDE * i;

		memset(tile, 0, DIP_TILE_STRIDE);
		if (on)
			memcpy(tile, job->lsc_tiles[i], sizeof(job->lsc_tiles[i]));
		else
			memcpy(tile, job->tiles[i], sizeof(job->tiles[i]));
	}
}

static void dip_tune(struct redmi_camera *cam, u32 digital)
{
	const struct redmi_isp_params *p = &cam->params;
	const struct redmi_isp_settings *s = &p->settings;
	const struct redmi_job *job = jobs[cam->active->path];
	u32 *regs = cam->hw->cpu[REGS];
	unsigned int i;

	/* OBC carries forward and reciprocal WB gain in Q9. The DIP DGN
	 * coefficients use Q12, two frame times behind sensor programming.
	 */
	regs[0x2244 / 4] = s->blue << 16 | s->red;
	regs[0x2248 / 4] = s->green;
	regs[0x224c / 4] = DIV_ROUND_CLOSEST(512U * 512, s->blue) << 16 |
			   DIV_ROUND_CLOSEST(512U * 512, s->red);
	regs[0x2250 / 4] = DIV_ROUND_CLOSEST(512U * 512, s->green);
	for (i = 0; i < 4; i++) {
		regs[0x225c / 4 + i] = (s->black_delta[i] - s->black * 16) & GENMASK(21, 0);
		regs[0x2300 / 4 + i] = digital << 2;
	}
	regs[0x2380 / 4] = s->green << 16 | s->blue;
	regs[0x2384 / 4] = s->red << 16 | s->green;
	regs[0x23fc / 4] = s->hlr;
	for (i = 0; i < 3; i++) {
		const s32 *row = p->ccm + 3 * i;

		regs[0x3040 / 4 + 2 * i] = (row[0] & 0x1fff) | ((row[1] & 0x1fff) << 16);
		regs[0x3044 / 4 + 2 * i] = row[2] & 0x1fff;
	}
	for (i = 0; i < ARRAY_SIZE(p->gamma); i++)
		regs[0x30c0 / 4 + i] = p->gamma[i] * 0x100401;
	set_fields(regs, p->obc, obc_fields, ARRAY_SIZE(p->obc), job);
	set_fields(regs, p->dm, dm_fields, ARRAY_SIZE(p->dm), job);
	set_fields(regs, p->ynr, ynr_fields, ARRAY_SIZE(p->ynr), job);
	set_fields(regs, p->bpc, bpc_fields, ARRAY_SIZE(p->bpc), job);
	set_fields(regs, p->cnr, cnr_fields, ARRAY_SIZE(p->cnr), job);
	set_fields(regs, p->abf, abf_fields, ARRAY_SIZE(p->abf), job);
	set_fields(regs, p->ccr, ccr_fields, ARRAY_SIZE(p->ccr), job);
	set_fields(regs, p->ee, ee_fields, ARRAY_SIZE(p->ee), job);
	memcpy(&regs[0x4300 / 4], p->ynr_lut, sizeof(p->ynr_lut));
	dip_shading(cam, job);
}

static void quarantine(struct redmi_hw *hw)
{
	/* Never release an IOVA while a bus master might still access it. */
	if (!hw->poisoned) {
		dev_err(hw->sv->dev, "DMA failed to quiesce, retaining mappings until reboot\n");
		hw->poisoned = true;
		__module_get(THIS_MODULE);
	}
}

bool redmi_hw_quarantined(struct redmi_camera *cam)
{
	return cam->hw->poisoned;
}

static int dip_reset(struct redmi_hw *hw)
{
	static const u32 reset[] = { 3, 2, 6, 2 };
	void __iomem *d = hw->dip->base;
	int i;

	if (readl(d + DIP_RESET) == 2) {
		for (i = 0; i < ARRAY_SIZE(reset); i++) {
			writel(reset[i], d + DIP_RESET);
			usleep_range(1000, 1200);
		}
	}
	if (dip_idle(d))
		for (i = 0x1010; i < 0x102c; i += 4)
			writel(0, d + i);
	if (!dip_idle(d) || readl(d) != 0x3fffffff) {
		dev_err(hw->dip->dev, "DIP idle %#x start %#x reset %#x DMA %#x/%#x/%#x\n",
			readl(d), readl(d + DIP_START), readl(d + DIP_RESET),
			readl(d + 0x1150), readl(d + 0x1154), readl(d + 0x1158));
		quarantine(hw);
		return -EIO;
	}
	return 0;
}

int redmi_hw_process(struct redmi_camera *cam, dma_addr_t dst, u32 digital)
{
	struct redmi_hw *hw = cam->hw;
	void __iomem *d = hw->dip->base;
	const u16 ports[] = { DIP_IMGI, DIP_IMG3O, DIP_TDRI, DIP_CQ_BASE, 0x11ac, DIP_IMGCI };
	u32 values[] = {
		lower_32_bits(hw->bus[cam->sequence & 1]), lower_32_bits(dst),
		lower_32_bits(hw->bus[TDR]), lower_32_bits(hw->bus[CQ]),
		readl(d + 0x11ac) | 0xc00, lower_32_bits(hw->bus[SHADING]),
	};
	u32 before[ARRAY_SIZE(ports)], status;
	int ret = 0, i;

	if (!redmi_dma_valid(dst, REDMI_BYTES))
		return -ERANGE;
	dip_tune(cam, digital);
	dma_wmb();
	for (i = 0; i < ARRAY_SIZE(ports); i++)
		before[i] = readl(d + ports[i]);
	for (i = 0; i < ARRAY_SIZE(ports); i++) {
		writel(values[i], d + ports[i]);
		if (readl(d + ports[i]) != values[i]) {
			ret = -EIO;
			goto reset;
		}
	}

	for (i = 0; i < DIP_TILES; i++) {
		writel(lower_32_bits(hw->bus[TDR]) + i * DIP_TILE_STRIDE, d + DIP_TDRI);
		writel(1, d + DIP_START);
		ret = readl_poll_timeout(d + DIP_START, status, !status, 200, 100000);
		if (ret || !(readl(d + DIP_DONE) & 1) || readl(d + DIP_RESET) != 2) {
			dev_err(hw->dip->dev, "frame %u tile %d stalled (%#x)\n",
				cam->sequence, i, status);
			ret = ret ?: -EIO;
			break;
		}
	}
reset:
	if (dip_reset(hw))
		return -EIO;
	for (i = 0; i < ARRAY_SIZE(ports); i++)
		writel(before[i], d + ports[i]);
	dma_rmb();
	return ret;
}

void redmi_hw_meter(struct redmi_camera *cam, struct redmi_isp_stats *stats)
{
	struct redmi_hw *hw = cam->hw;
	unsigned int index = cam->sequence & 1;
	const u8 *raw = hw->cpu[index];
	bool front = cam->active->path == FRONT;
	int black = cam->params.settings.black;
	unsigned int x, y;

	/* The other plane is being captured. Finish CPU access before
	 * redmi_hw_wait() can enqueue this plane for reuse.
	 */
	invalidate_kernel_vmap_range(hw->cpu[index], lengths[index]);
	dma_sync_sgtable_for_cpu(hw->sv->dev, hw->raw[index], DMA_BIDIRECTIONAL);
	/* Average green on the 48-pixel grid used by the old preview. Only
	 * unsaturated Bayer quads above the black floor take part in AWB.
	 */
	for (y = 0; y + 1 < REDMI_HEIGHT; y += 48) {
		for (x = 0; x + 1 < REDMI_WIDTH; x += 48) {
			const u8 *q = raw + y * REDMI_WIDTH + x;
			u32 r = q[!front], g = q[front];
			u32 b = q[REDMI_WIDTH + front], h = q[REDMI_WIDTH + !front];

			stats->samples++;
			stats->green_sum += g + h;
			stats->histogram[(g + h) >> 5]++;
			if (min(min(r, g), min(b, h)) <= black || max(max(r, g), max(b, h)) == 255)
				continue;
			stats->valid++;
			stats->red_sum += r;
			stats->green_valid_sum += g + h;
			stats->blue_sum += b;
		}
	}
	static_assert(REDMI_WIDTH == REDMI_AF_COLS * REDMI_AF_TILE);
	static_assert(REDMI_HEIGHT == REDMI_AF_ROWS * REDMI_AF_TILE);
	if (!front)
		redmi_af_meter(raw, stats);
	raw_to_device(hw, index);
}

int redmi_hw_start(struct redmi_camera *cam)
{
	struct redmi_hw *hw = cam->hw;
	void __iomem *c = hw->sv->base;
	unsigned int slot = cam->active->path;
	int ret;

	if (hw->poisoned)
		return -EIO;
	/* LARB17 keeps RAWB alive throughout LARB13 transactions. */
	ret = pm_runtime_resume_and_get(hw->sv->larb);
	if (ret < 0)
		return ret;
	ret = power_on(hw->sv);
	if (ret) {
		pm_runtime_put_sync(hw->sv->larb);
		return ret;
	}
	hw->sv_on = true;
	ret = alloc_buffers(hw);
	if (ret)
		goto fail;
	if (readl(c + SV_MODULE) != 0x50000000 || readl(c + SV_INT_EN) ||
	    readl(c + SV_TG_MODE) || readl(c + SV_TG_VF) || readl(c + SV_IMGO)) {
		ret = -EBUSY;
		goto fail;
	}
	ret = sv_reset(hw);
	if (ret)
		goto fail;
	ret = redmi_sensor_prepare(cam->sensors, slot);
	if (ret)
		goto fail;
	redmi_calibrate(cam->sensors, &cam->stats.calibration);
	receiver(hw, slot);
	ret = sv_setup(hw);
	if (ret)
		goto fail;
	ret = power_on(hw->dip);
	if (ret)
		goto fail;
	hw->dip_on = true;
	ret = dip_setup(cam);
	if (ret)
		goto fail;
	if (hw->sv->irq > 0)
		enable_irq(hw->sv->irq);
	hw->vf_on = true;
	writel(1, c + SV_TG_VF);
	ret = redmi_sensor_adjust(cam->sensors, NULL, &cam->params.settings);
	if (ret)
		goto fail;
	cam->programmed = cam->params.settings;
	ret = v4l2_subdev_enable_streams(&cam->entity[slot].sd, 0, BIT_ULL(0));
	if (!ret)
		return 0;
fail:
	dev_err(cam->dev, "camera %u start failed: %d\n", slot, ret);
	redmi_hw_stop(cam);
	return ret;
}

void redmi_hw_stop(struct redmi_camera *cam)
{
	struct redmi_hw *hw = cam->hw;
	void __iomem *c = hw->sv->base;
	struct v4l2_subdev *sensor = &cam->entity[cam->active->path].sd;
	u32 val;

	if (!hw->sv_on)
		return;
	if (hw->vf_on) {
		/* TG needs sensor sync pulses until the last frame boundary. */
		writel(0, c + SV_TG_VF);
		if (readl_poll_timeout(c + SV_TG_STATE, val,
				       FIELD_GET(GENMASK(13, 8), val) < 2, 1000, 150000))
			dev_warn(cam->dev, "CAMSV TG stop timeout: %#x\n", val);
		if (hw->sv->irq > 0)
			disable_irq(hw->sv->irq);
		if (v4l2_subdev_is_streaming(sensor))
			v4l2_subdev_disable_streams(sensor, 0, BIT_ULL(0));
		writel(readl(c + SV_MODULE) & ~BIT(4), c + SV_MODULE);
		hw->vf_on = false;
	}
	redmi_sensor_off(cam->sensors);
	if (hw->nsaved) {
		restore(hw);
		if (sv_reset(hw))
			quarantine(hw);
	}
	if (hw->poisoned)
		return;
	if (hw->dip_on) {
		power_off(hw->dip);
		/* Drain LARB9 after the AXI handshake without rearming DIP. */
		usleep_range(2000, 3000);
		if (pm_runtime_resume_and_get(hw->dip->larb) >= 0)
			pm_runtime_put_sync(hw->dip->larb);
		hw->dip_on = false;
	}
	free_buffers(hw);
	power_off(hw->sv);
	pm_runtime_put_sync(hw->sv->larb);
	hw->sv_on = false;
}
