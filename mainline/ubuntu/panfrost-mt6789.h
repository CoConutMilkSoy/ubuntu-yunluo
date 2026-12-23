/* SPDX-License-Identifier: GPL-2.0-only */
/* L83 MFG clock gating and startup order from gpufreq_mt6789.c. */
#include <linux/iopoll.h>

static int mt6789_mali_supplies(struct panfrost_device *pfdev)
{
	struct device *dev = pfdev->base.dev;
	int ret;

	if (!of_device_is_compatible(dev->of_node, "mediatek,mt6789-mali"))
		return 0;

	/* Both rails must precede MFG0. OPP subsequently owns the VGPU
	 * voltage vote. The initial table uses a single VSRAM level. */
	ret = devm_regulator_get_enable(dev, "mali");
	if (ret)
		return ret;
	ret = devm_regulator_get_enable(dev, "sram");
	if (ret)
		return ret;

	pfdev->mfg = devm_platform_ioremap_resource(to_platform_device(dev), 1);
	return PTR_ERR_OR_ZERO(pfdev->mfg);
}

static int mt6789_mali_clocks(struct panfrost_device *pfdev)
{
	struct device *dev = pfdev->base.dev;
	struct clk *mux, *ref, *pll;
	int ret;

	if (!pfdev->mfg)
		return 0;
	mux = devm_clk_get(dev, "core");
	if (IS_ERR(mux))
		return PTR_ERR(mux);
	ref = devm_clk_get_enabled(dev, "ref");
	if (IS_ERR(ref))
		return PTR_ERR(ref);
	pll = devm_clk_get(dev, "pll");
	if (IS_ERR(pll))
		return PTR_ERR(pll);
	ret = clk_set_parent(mux, ref);
	if (ret)
		return ret;
	ret = clk_set_rate(pll, 390000000);
	if (ret)
		return ret;
	return clk_set_parent(mux, pll);
}

static int mt6789_mali_gate(struct panfrost_device *pfdev)
{
	void __iomem *mfg = pfdev->mfg;
	u32 value;
	int ret;

	if (!mfg)
		return 0;
	/* The gate and async bridge lose state across MFG domain shutdown. */
	writel(BIT(0), mfg + 0x8);
	ret = readl_poll_timeout(mfg, value, !(value & BIT(0)), 1, 1000);
	if (ret)
		return ret;
	writel(readl(mfg + 0x20) | GENMASK(25, 22), mfg + 0x20);
	writel(readl(mfg + 0xb0) & ~GENMASK(10, 9), mfg + 0xb0);
	writel(readl(mfg + 0xb4) | BIT(4), mfg + 0xb4);
	writel((readl(mfg + 0xb0) | BIT(19)) & ~BIT(8), mfg + 0xb0);
	writel(readl(mfg + 0x24) | BIT(0), mfg + 0x24);
	writel(readl(mfg + 0xf60) | BIT(0), mfg + 0xf60);
	return 0;
}
