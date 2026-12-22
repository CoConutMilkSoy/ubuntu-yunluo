// SPDX-License-Identifier: GPL-2.0-only
/* MT6789 INFRA_AO clock gates used by the Redmi Pad UFS host. */
#include <linux/module.h>
#include <linux/platform_device.h>

#include "clk-gate.h"
#include "clk-mtk.h"
#include <dt-bindings/clock/mediatek,mt6789-infracfg.h>

static const struct mtk_gate_regs infra2 = {
	.set_ofs = 0xa4,
	.clr_ofs = 0xa8,
	.sta_ofs = 0xac,
};

#define GATE_INFRA2(id, name, parent, bit) \
	GATE_MTK(id, name, parent, &infra2, bit, &mtk_clk_gate_ops_setclr)

static const struct mtk_gate infra_clks[] = {
	GATE_INFRA2(CLK_INFRA_UNIPRO_SYSCLK, "infra_unipro_sysclk", "ufs_ck", 11),
	GATE_INFRA2(CLK_INFRA_UNIPRO_TICK, "infra_unipro_tick", "clk26m", 12),
	GATE_INFRA2(CLK_INFRA_UFS_SAP_BCLK, "infra_ufs_sap_bclk", "clk26m", 13),
	GATE_INFRA2(CLK_INFRA_UFS, "infra_ufs", "ufs_ck", 28),
	GATE_INFRA2(CLK_INFRA_UFS_AES, "infra_ufs_aes", "aes_ufsfde_ck", 29),
};

static const struct mtk_clk_desc infra_desc = {
	.clks = infra_clks,
	.num_clks = ARRAY_SIZE(infra_clks),
};

static const struct of_device_id mt6789_infra_of_match[] = {
	{ .compatible = "mediatek,mt6789-infracfg-ao", .data = &infra_desc },
	{ }
};
MODULE_DEVICE_TABLE(of, mt6789_infra_of_match);

static struct platform_driver mt6789_infra_driver = {
	.probe = mtk_clk_simple_probe,
	.remove = mtk_clk_simple_remove,
	.driver = {
		.name = "clk-mt6789-infracfg",
		.of_match_table = mt6789_infra_of_match,
	},
};
module_platform_driver(mt6789_infra_driver);

MODULE_DESCRIPTION("MediaTek MT6789 UFS infrastructure clocks");
MODULE_LICENSE("GPL");
