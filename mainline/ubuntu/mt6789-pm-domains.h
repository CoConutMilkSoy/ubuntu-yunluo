/* SPDX-License-Identifier: GPL-2.0-only */
/* MT6789 SPM and AXI protection sequence from MediaTek mtk-scpsys-mt6789. */
#include "mtk-pm-domains.h"

static enum scpsys_bus_prot_block mt6789_blocks[] = {
	BUS_PROT_BLOCK_INFRA,
};

static const struct scpsys_domain_data mt6789_domains[] = {
	[6] = {
		.name = "isp",
		.sta_mask = BIT(13),
		.ctl_offs = 0x334,
		.pwr_sta_offs = 0x16c,
		.pwr_sta2nd_offs = 0x170,
		.sram_pdn_bits = BIT(8),
		.sram_pdn_ack_bits = BIT(12),
		.bp_cfg = {
			BUS_PROT_WR_IGN(INFRA, BIT(8), 0xdcc, 0xdd0, 0xdd8),
			BUS_PROT_WR_IGN(INFRA, BIT(9), 0xdcc, 0xdd0, 0xdd8),
		},
		.caps = MTK_SCPD_KEEP_DEFAULT_OFF,
	},
	[12] = {
		.name = "cam",
		.sta_mask = BIT(23),
		.ctl_offs = 0x35c,
		.pwr_sta_offs = 0x16c,
		.pwr_sta2nd_offs = 0x170,
		.sram_pdn_bits = BIT(8),
		.sram_pdn_ack_bits = BIT(12),
		.bp_cfg = {
			BUS_PROT_WR_IGN(INFRA, BIT(0) | BIT(2), 0x2d4, 0x2d8, 0x2ec),
			BUS_PROT_WR_IGN(INFRA, BIT(1) | BIT(3), 0x2d4, 0x2d8, 0x2ec),
		},
		.caps = MTK_SCPD_KEEP_DEFAULT_OFF,
	},
	[14] = {
		.name = "cam_rawb",
		.sta_mask = BIT(25),
		.ctl_offs = 0x364,
		.pwr_sta_offs = 0x16c,
		.pwr_sta2nd_offs = 0x170,
		.sram_pdn_bits = BIT(8),
		.sram_pdn_ack_bits = BIT(12),
		.caps = MTK_SCPD_KEEP_DEFAULT_OFF,
	},
	[11] = {
		.name = "audio",
		.sta_mask = BIT(22),
		.ctl_offs = 0x358,
		.pwr_sta_offs = 0x16c,
		.pwr_sta2nd_offs = 0x170,
		.sram_pdn_bits = BIT(8),
		.sram_pdn_ack_bits = BIT(12),
		.bp_cfg = {
			BUS_PROT_WR_IGN(INFRA, BIT(4), 0x714, 0x718, 0x724),
		},
		.caps = MTK_SCPD_KEEP_DEFAULT_OFF,
	},
	[1] = {
		.name = "conn",
		.sta_mask = BIT(1),
		.ctl_offs = 0x304,
		.pwr_sta_offs = 0x16c,
		.pwr_sta2nd_offs = 0x170,
		.bp_cfg = {
			BUS_PROT_WR_IGN(INFRA, BIT(13) | BIT(18), 0x2a0, 0x2a4, 0x228),
			BUS_PROT_WR_IGN(INFRA, BIT(14), 0x2a0, 0x2a4, 0x228),
			BUS_PROT_WR_IGN(INFRA, BIT(10), 0x2a8, 0x2ac, 0x258),
		},
		.caps = MTK_SCPD_KEEP_DEFAULT_OFF,
	},
	[2] = {
		.name = "mfg0",
		.sta_mask = BIT(2),
		.ctl_offs = 0x308,
		.pwr_sta_offs = 0x16c,
		.pwr_sta2nd_offs = 0x170,
		.sram_pdn_bits = BIT(8),
		.sram_pdn_ack_bits = BIT(12),
		.caps = MTK_SCPD_KEEP_DEFAULT_OFF,
	},
	[3] = {
		.name = "mfg1",
		.sta_mask = BIT(3),
		.ctl_offs = 0x30c,
		.pwr_sta_offs = 0x16c,
		.pwr_sta2nd_offs = 0x170,
		.sram_pdn_bits = BIT(8),
		.sram_pdn_ack_bits = BIT(12),
		.bp_cfg = {
			BUS_PROT_WR_IGN(INFRA, BIT(21), 0x2a8, 0x2ac, 0x258),
			BUS_PROT_WR_IGN(INFRA, BIT(5) | BIT(6), 0x714, 0x718, 0x724),
			BUS_PROT_WR_IGN(INFRA, BIT(21) | BIT(22), 0x2a0, 0x2a4, 0x228),
			BUS_PROT_WR_IGN(INFRA, BIT(7), 0x714, 0x718, 0x724),
		},
		.caps = MTK_SCPD_KEEP_DEFAULT_OFF,
	},
	[4] = {
		.name = "mfg2",
		.sta_mask = BIT(4),
		.ctl_offs = 0x310,
		.pwr_sta_offs = 0x16c,
		.pwr_sta2nd_offs = 0x170,
		.sram_pdn_bits = BIT(8),
		.sram_pdn_ack_bits = BIT(12),
		.caps = MTK_SCPD_KEEP_DEFAULT_OFF,
	},
	[5] = {
		.name = "mfg3",
		.sta_mask = BIT(5),
		.ctl_offs = 0x314,
		.pwr_sta_offs = 0x16c,
		.pwr_sta2nd_offs = 0x170,
		.sram_pdn_bits = BIT(8),
		.sram_pdn_ack_bits = BIT(12),
		.caps = MTK_SCPD_KEEP_DEFAULT_OFF,
	},
};

static const struct scpsys_soc_data mt6789_scpsys_data = {
	.domains_data = mt6789_domains,
	.num_domains = ARRAY_SIZE(mt6789_domains),
	.bus_prot_blocks = mt6789_blocks,
	.num_bus_prot_blocks = ARRAY_SIZE(mt6789_blocks),
};
