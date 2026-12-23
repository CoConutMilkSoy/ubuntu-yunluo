// SPDX-License-Identifier: GPL-2.0-only
/* Exclusive ISP6s session for the board's privileged hardware worker. */
#include <linux/clk.h>
#include <linux/file.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/iommu.h>
#include <linux/iopoll.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/sizes.h>

struct cam_reg { u16 reg; u32 val; };
#include "tables.h"

static const size_t sizes[] = { SZ_2M, SZ_2M, SZ_4K, SZ_64K, SZ_16K, SZ_64K, SZ_8M };
struct engine {
	struct device *dev;
	struct clk_bulk_data *clks;
	int num;
	void __iomem *base;
	struct resource *regs[3];
	struct device *larb;
	struct miscdevice misc;
	atomic_t busy;
	bool dip;
	struct sg_table *sgt[ARRAY_SIZE(sizes)];
	dma_addr_t iova[ARRAY_SIZE(sizes)];
};

/* DIP consumes CAMSV buffers. Hold a file reference until DIP is idle,
 * including when userspace is terminated with both devices still open.
 */
static DEFINE_MUTEX(session_lock);
static struct file *capture_file;
static struct file *dip_source;

static void disable(struct engine *e)
{
	clk_bulk_disable_unprepare(e->num, e->clks);
	pm_runtime_put_sync(e->dev);
	if (!e->dip)
		pm_runtime_put_sync(e->larb);
}

static void free_buffers(struct engine *e)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(sizes); i++)
		if (e->sgt[i]) {
			dma_free_noncontiguous(e->dev, sizes[i], e->sgt[i], DMA_BIDIRECTIONAL);
			e->sgt[i] = NULL;
		}
}

static int acquire(struct inode *inode, struct file *file)
{
	struct engine *e = container_of(file->private_data, struct engine, misc);
	int i, ret;

	if (!capable(CAP_SYS_RAWIO) || !capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (atomic_xchg(&e->busy, 1))
		return -EBUSY;
	file->private_data = e;
	if (e->dip) {
		mutex_lock(&session_lock);
		if (capture_file)
			dip_source = get_file_active(&capture_file);
		mutex_unlock(&session_lock);
		if (!dip_source) {
			ret = -ENODEV;
			goto fail;
		}
	}
	if (!e->dip) {
		ret = pm_runtime_resume_and_get(e->larb);
		if (ret < 0)
			goto fail;
	}
	ret = pm_runtime_resume_and_get(e->dev);
	if (ret < 0)
		goto raw;
	ret = clk_bulk_prepare_enable(e->num, e->clks);
	if (ret)
		goto pm;
	if (e->dip) {
		if (readl(e->base + 0x1000) || readl(e->base + 0x1004) != 2) {
			ret = -EBUSY;
			goto clocks;
		}
		for (i = 0; i < ARRAY_SIZE(dip_init); i++)
			writel(dip_init[i].val, e->base + dip_init[i].reg);
	} else {
		for (i = 0; i < ARRAY_SIZE(sizes); i++) {
			dma_addr_t a;

			e->sgt[i] = dma_alloc_noncontiguous(e->dev, sizes[i], DMA_BIDIRECTIONAL, GFP_KERNEL, 0);
			if (!e->sgt[i]) {
				ret = -ENOMEM;
				goto clocks;
			}
			a = e->iova[i] = sg_dma_address(e->sgt[i]->sgl);
			if (e->sgt[i]->nents != 1 || sg_dma_len(e->sgt[i]->sgl) < sizes[i] ||
			    upper_32_bits(a) != 2 || !lower_32_bits(a) ||
			    upper_32_bits(a + sizes[i] - 1) != 2) {
				dev_err(e->dev, "unexpected bank for %pad\n", &a);
				ret = -ERANGE;
				goto clocks;
			}
		}
	}
	if (!e->dip) {
		mutex_lock(&session_lock);
		capture_file = file;
		mutex_unlock(&session_lock);
	}
	return 0;
clocks:
	free_buffers(e);
	clk_bulk_disable_unprepare(e->num, e->clks);
pm:
	pm_runtime_put_sync(e->dev);
raw:
	if (!e->dip)
		pm_runtime_put_sync(e->larb);
fail:
	if (e->dip && dip_source) {
		fput(dip_source);
		dip_source = NULL;
	}
	atomic_set(&e->busy, 0);
	return ret;
}

static int release(struct inode *inode, struct file *file)
{
	struct engine *e = file->private_data;
	u32 v;

	if (e->dip) {
		if (readl(e->base + 0x1000) || readl(e->base + 0x1004) != 2)
			goto quarantine;
	} else {
		mutex_lock(&session_lock);
		capture_file = NULL;
		mutex_unlock(&session_lock);
		writel(0, e->base + 0x134);
		writel(1, e->base + 0x20);
		if (readl_poll_timeout(e->base + 0x20, v, (v & 3) == 3, 100, 100000))
			goto quarantine;
		writel(4, e->base + 0x20);
		writel(0, e->base + 0x20);
		free_buffers(e);
	}
	disable(e);
	/*
	 * After the final DIP tile the first domain-off can stop at the AXI
	 * protection handshake. Drain LARB9 alone, without rearming DIP,
	 * and let genpd finish the power-off before the next session.
	 */
	if (e->dip) {
		usleep_range(2000, 3000);
		if (pm_runtime_resume_and_get(e->larb) >= 0)
			pm_runtime_put_sync(e->larb);
		fput(dip_source);
		dip_source = NULL;
	}
	atomic_set(&e->busy, 0);
	return 0;
quarantine:
	dev_err(e->dev, "engine failed to quiesce, retaining power until reboot\n");
	__module_get(THIS_MODULE);
	return -EBUSY;
}

static long control(struct file *f, unsigned int cmd, unsigned long arg)
{
	struct engine *e = f->private_data;
	u64 index;

	if (e->dip)
		return -ENOTTY;
	if (cmd == 0x5921 || cmd == 0x5922) {
		if (arg >= ARRAY_SIZE(sizes))
			return -EINVAL;
		if (cmd == 0x5921)
			dma_sync_sgtable_for_cpu(e->dev, e->sgt[arg], DMA_BIDIRECTIONAL);
		else
			dma_sync_sgtable_for_device(e->dev, e->sgt[arg], DMA_BIDIRECTIONAL);
		return 0;
	}
	if (cmd != 0x5920)
		return -ENOTTY;
	if (get_user(index, (u64 __user *)arg))
		return -EFAULT;
	if (index >= ARRAY_SIZE(sizes))
		return -EINVAL;
	return put_user(e->iova[index], (u64 __user *)arg);
}

static int map(struct file *f, struct vm_area_struct *vma)
{
	struct engine *e = f->private_data;
	unsigned long len = vma->vm_end - vma->vm_start;
	unsigned long index = vma->vm_pgoff;
	int i;

	if (!capable(CAP_SYS_RAWIO) || !(vma->vm_flags & VM_SHARED) ||
	    (vma->vm_flags & VM_EXEC))
		return -EPERM;
	vm_flags_clear(vma, VM_MAYEXEC);
	vm_flags_set(vma, VM_DONTCOPY | VM_DONTDUMP | VM_DONTEXPAND);
	if (!e->dip && index < ARRAY_SIZE(sizes) && len == sizes[index]) {
		vma->vm_pgoff = 0;
		return dma_mmap_noncontiguous(e->dev, vma, len, e->sgt[index]);
	}
	for (i = 0; i < ARRAY_SIZE(e->regs) && e->regs[i]; i++) {
		struct resource *r = e->regs[i];

		if (index == PHYS_PFN(r->start) && len == resource_size(r)) {
			vma->vm_pgoff = 0;
			vma->vm_page_prot = pgprot_noncached(vma->vm_page_prot);
			return vm_iomap_memory(vma, r->start, len);
		}
	}
	return -EINVAL;
}

static const struct file_operations ops = {
	.owner = THIS_MODULE, .open = acquire, .release = release,
	.unlocked_ioctl = control, .mmap = map,
};

static void drop(void *dev)
{
	put_device(dev);
}

static int probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct engine *e;
	int i, ret;

	if (!device_iommu_mapped(dev))
		return -ENODEV;
	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(34));
	if (ret)
		return ret;
	e = devm_kzalloc(dev, sizeof(*e), GFP_KERNEL);
	if (!e)
		return -ENOMEM;
	e->dev = dev;
	e->dip = of_device_is_compatible(dev->of_node, "xiaomi,yunluo-dip");
	{
		struct device_node *np = of_parse_phandle(dev->of_node, "mediatek,larbs", 0);
		struct platform_device *supplier = of_find_device_by_node(np);

		of_node_put(np);
		if (!supplier)
			return -EPROBE_DEFER;
		e->larb = &supplier->dev;
		ret = devm_add_action_or_reset(dev, drop, e->larb);
		if (ret)
			return ret;
	}
	for (i = 0; i < (e->dip ? 1 : 3); i++) {
		void __iomem *base;

		struct resource *r = platform_get_resource(pdev, IORESOURCE_MEM, i);

		if (!r)
			return -EINVAL;
		e->regs[i] = devm_kmemdup(dev, r, sizeof(*r), GFP_KERNEL);
		if (!e->regs[i])
			return -ENOMEM;
		/* Only CSI0/CSI1 are wired. Never expose the adjacent SMI blocks. */
		if (i == 1) {
			if (resource_size(r) < SZ_16K)
				return -EINVAL;
			e->regs[i]->end = r->start + SZ_16K - 1;
		}
		base = devm_ioremap_resource(dev, e->regs[i]);
		if (IS_ERR(base))
			return PTR_ERR(base);
		if (!i)
			e->base = base;
	}
	e->num = devm_clk_bulk_get_all(dev, &e->clks);
	if (e->num < 0)
		return e->num;
	if (e->num != (e->dip ? 4 : 12))
		return -EINVAL;
	ret = devm_pm_runtime_enable(dev);
	if (ret)
		return ret;
	e->misc = (struct miscdevice){ .minor = MISC_DYNAMIC_MINOR,
		.name = e->dip ? "yun-dip" : "yun-camsv",
		.fops = &ops, .mode = 0600, .parent = dev };
	platform_set_drvdata(pdev, e);
	return misc_register(&e->misc);
}

static void remove_engine(struct platform_device *pdev)
{
	struct engine *e = platform_get_drvdata(pdev);

	misc_deregister(&e->misc);
}

static const struct of_device_id ids[] = {
	{ .compatible = "xiaomi,yunluo-camsv4" },
	{ .compatible = "xiaomi,yunluo-dip" }, {}
};
MODULE_DEVICE_TABLE(of, ids);
static struct platform_driver isp_driver = {
	.driver = { .name = "yun-isp", .of_match_table = ids, .suppress_bind_attrs = true },
	.probe = probe, .remove = remove_engine,
};
module_platform_driver(isp_driver);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Redmi Pad CAMSV4 and ISP6s DIP session");
