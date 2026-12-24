// SPDX-License-Identifier: GPL-2.0-only
/* MT6789 clocks used by UFS, USB, SPI, PWRAP and connectivity. Register layouts from MediaTek's
 * MT6789 Android 5.10 clock drivers (clk-mt6789.c and clk-mt6789-bus.c).
 */
#include <linux/module.h>
#include <linux/clk.h>
#include <linux/of.h>
#include <linux/platform_device.h>

#include "clk-gate.h"
#include "clk-mtk.h"
#include "clk-mux.h"
#include "clk-pll.h"
#include <dt-bindings/clock/mediatek,mt6789-infracfg.h>

/* Keep MFGPLL on /4 through 948 MHz, then /2 starting at 962 MHz. */
static const struct mtk_pll_div_table mfg_divs[] = {
	{ 0, 3800000000UL }, { 1, 1900000000UL }, { 2, 950000000UL }, {}
};

static const struct mtk_pll_data apmixed_plls[] = {
	{
		.id = CLK_APMIXED_APLL1, .name = "apll1",
		.reg = 0x318, .pwr_reg = 0x328,
		.pd_reg = 0x31c, .pd_shift = 24, .pcw_reg = 0x320,
		.tuner_reg = 0x40, .tuner_en_reg = 0xc, .tuner_en_bit = 0,
		.pcwbits = 32, .pcwibits = 8,
		.fmin = 1500000000UL, .fmax = 3800000000UL,
	},
	{
		.id = CLK_APMIXED_APLL2, .name = "apll2",
		.reg = 0x32c, .pwr_reg = 0x33c,
		.pd_reg = 0x330, .pd_shift = 24, .pcw_reg = 0x334,
		.tuner_reg = 0x44, .tuner_en_reg = 0xc, .tuner_en_bit = 5,
		.pcwbits = 32, .pcwibits = 8,
		.fmin = 1500000000UL, .fmax = 3800000000UL,
	},
	{
		.id = CLK_APMIXED_MFGPLL, .name = "mfgpll",
		.div_table = mfg_divs,
		.reg = 0x268, .pwr_reg = 0x274,
		.pd_reg = 0x26c, .pd_shift = 24, .pcw_reg = 0x26c,
		.pcwbits = 22, .pcwibits = 8,
		.fmin = 1500000000UL, .fmax = 3800000000UL,
	},
	{
		.id = CLK_APMIXED_USBPLL, .name = "usbpll",
		.reg = 0x3c4, .en_reg = 0x3cc, .pll_en_bit = 2,
		.pwr_reg = 0x3cc, .flags = HAVE_RST_BAR, .rst_bar_mask = BIT(23),
		.pd_reg = 0x3c4, .pd_shift = 24, .pcw_reg = 0x3c4,
		.pcwbits = 22, .pcwibits = 8,
		.fmin = 1500000000UL, .fmax = 3800000000UL,
	}, {
		.id = CLK_APMIXED_MSDCPLL, .name = "msdcpll",
		/* Also supplies LK's UFS clock until the host takes over. */
		.flags = PLL_AO,
		.reg = 0x350, .pwr_reg = 0x35c,
		.pd_reg = 0x354, .pd_shift = 24, .pcw_reg = 0x354,
		.pcwbits = 22, .pcwibits = 8,
		.fmin = 1500000000UL, .fmax = 3800000000UL,
	}, {
		.id = CLK_APMIXED_UNIVPLL, .name = "univpll",
		.reg = 0x308, .pwr_reg = 0x314, .en_mask = GENMASK(31, 24),
		.flags = HAVE_RST_BAR | PLL_AO, .rst_bar_mask = BIT(23),
		.pd_reg = 0x30c, .pd_shift = 24, .pcw_reg = 0x30c,
		.pcwbits = 22, .pcwibits = 8,
		.fmin = 1500000000UL, .fmax = 3800000000UL,
	},
};

static int mt6789_apmixed_probe(struct platform_device *pdev)
{
	struct clk_hw_onecell_data *data;
	int ret;

	data = mtk_alloc_clk_data(ARRAY_SIZE(apmixed_plls));
	if (!data)
		return -ENOMEM;
	ret = mtk_clk_register_plls(&pdev->dev, apmixed_plls,
				    ARRAY_SIZE(apmixed_plls), data);
	if (ret)
		goto free;
	ret = of_clk_add_hw_provider(pdev->dev.of_node, of_clk_hw_onecell_get, data);
	if (ret) {
		mtk_clk_unregister_plls(apmixed_plls, ARRAY_SIZE(apmixed_plls), data);
		goto free;
	}
	platform_set_drvdata(pdev, data);
	return 0;
free:
	mtk_free_clk_data(data);
	return ret;
}

static void mt6789_apmixed_remove(struct platform_device *pdev)
{
	struct clk_hw_onecell_data *data = platform_get_drvdata(pdev);

	of_clk_del_provider(pdev->dev.of_node);
	mtk_clk_unregister_plls(apmixed_plls, ARRAY_SIZE(apmixed_plls), data);
	mtk_free_clk_data(data);
}

static const struct of_device_id mt6789_apmixed_match[] = {
	{ .compatible = "mediatek,mt6789-apmixedsys" },
	{ }
};

static struct platform_driver mt6789_apmixed_driver = {
	.probe = mt6789_apmixed_probe,
	.remove = mt6789_apmixed_remove,
	.driver = {
		.name = "clk-mt6789-apmixedsys",
		.of_match_table = mt6789_apmixed_match,
	},
};
builtin_platform_driver(mt6789_apmixed_driver);

/* The main system PLL is always on. Leave its programming to firmware. */
static const struct mtk_fixed_clk top_fixed[] = {
	FIXED_CLK(CLK_TOP_ULPOSC, "ulposc", NULL, 260000000UL),
	FIXED_CLK(CLK_TOP_MAINPLL, "mainpll", "clk26m", 2184000000UL),
};

static const struct mtk_fixed_factor top_factors[] = {
	FACTOR(CLK_TOP_CAM24, "cam24", "univpll", 1, 104),
	FACTOR(CLK_TOP_CAM48, "cam48", "univpll", 1, 52),
	FACTOR(CLK_TOP_CAM12, "cam12", "univpll", 1, 208),
	FACTOR(CLK_TOP_CAM6, "cam6", "univpll", 1, 416),
	FACTOR(CLK_TOP_UNIVPLL_D4, "univpll_d4", "univpll", 1, 4),
	FACTOR(CLK_TOP_UNIVPLL_D5, "univpll_d5", "univpll", 1, 5),
	FACTOR(CLK_TOP_UNIVPLL_D6_D2, "univpll_d6_d2", "univpll", 1, 12),
	FACTOR(CLK_TOP_CAM52, "cam52", "univpll", 1, 48),
	FACTOR(CLK_TOP_CAM26, "cam26", "univpll", 1, 96),
	FACTOR(CLK_TOP_CAM13, "cam13", "clk26m", 1, 2),
	FACTOR(CLK_TOP_MAINPLL_D5_D8, "mainpll_d5_d8", "mainpll", 1, 40),
	FACTOR(CLK_TOP_MAINPLL_D7_D8, "mainpll_d7_d8", "mainpll", 1, 56),
	FACTOR(CLK_TOP_MAINPLL_D4_D16, "mainpll_d4_d16", "mainpll", 1, 64),
	FACTOR(CLK_TOP_MAINPLL_D7_D4, "mainpll_d7_d4", "mainpll", 1, 28),
	FACTOR(CLK_TOP_UNIVPLL_D7, "univpll_d7", "univpll", 1, 7),
	FACTOR(CLK_TOP_APLL1_D2, "apll1_d2", "apll1", 1, 2),
	FACTOR(CLK_TOP_APLL1_D4, "apll1_d4", "apll1", 1, 4),
	FACTOR(CLK_TOP_APLL1_D8, "apll1_d8", "apll1", 1, 8),
	FACTOR(CLK_TOP_APLL2_D2, "apll2_d2", "apll2", 1, 2),
	FACTOR(CLK_TOP_APLL2_D4, "apll2_d4", "apll2", 1, 4),
	FACTOR(CLK_TOP_APLL2_D8, "apll2_d8", "apll2", 1, 8),
	FACTOR(CLK_TOP_MAINPLL_D7_D2, "mainpll_d7_d2", "mainpll", 1, 14),
	FACTOR(CLK_TOP_OSC_D4, "osc_d4", "ulposc", 1, 4),
	FACTOR(CLK_TOP_OSC_D8, "osc_d8", "ulposc", 1, 8),
	FACTOR(CLK_TOP_OSC_D10, "osc_d10", "ulposc", 1, 10),
	FACTOR(CLK_TOP_OSC_D16, "osc_d16", "ulposc", 1, 16),
	FACTOR(CLK_TOP_MSDCPLL_D2, "msdcpll_d2", "msdcpll", 1, 2),
	FACTOR(CLK_TOP_MSDCPLL_D4, "msdcpll_d4", "msdcpll", 1, 4),
	FACTOR(CLK_TOP_MAINPLL_D4, "mainpll_d4", "mainpll", 1, 4),
	FACTOR(CLK_TOP_MAINPLL_D4_D2, "mainpll_d4_d2", "mainpll", 1, 8),
	FACTOR(CLK_TOP_MAINPLL_D4_D4, "mainpll_d4_d4", "mainpll", 1, 16),
	FACTOR(CLK_TOP_MAINPLL_D4_D8, "mainpll_d4_d8", "mainpll", 1, 32),
	FACTOR(CLK_TOP_MAINPLL_D5_D2, "mainpll_d5_d2", "mainpll", 1, 10),
	FACTOR(CLK_TOP_MAINPLL_D5_D4, "mainpll_d5_d4", "mainpll", 1, 20),
	FACTOR(CLK_TOP_MAINPLL_D6, "mainpll_d6", "mainpll", 1, 6),
	FACTOR(CLK_TOP_MAINPLL_D6_D2, "mainpll_d6_d2", "mainpll", 1, 12),
	FACTOR(CLK_TOP_MAINPLL_D6_D4, "mainpll_d6_d4", "mainpll", 1, 24),
	FACTOR(CLK_TOP_UNIVPLL_D4_D2, "univpll_d4_d2", "univpll", 1, 8),
	FACTOR(CLK_TOP_UNIVPLL_D4_D4, "univpll_d4_d4", "univpll", 1, 16),
	FACTOR(CLK_TOP_UNIVPLL_D5_D2, "univpll_d5_d2", "univpll", 1, 10),
	FACTOR(CLK_TOP_UNIVPLL_D5_D4, "univpll_d5_d4", "univpll", 1, 20),
	FACTOR(CLK_TOP_UNIVPLL_D6, "univpll_d6", "univpll", 1, 6),
	FACTOR(CLK_TOP_UNIVPLL_D6_D4, "univpll_d6_d4", "univpll", 1, 24),
};

static const char * const usb_parents[] = {
	"clk26m", "univpll_d5_d4", "univpll_d6_d4", "univpll_d5_d2",
};

static const char * const spi_parents[] = {
	"clk26m", "mainpll_d5_d4", "mainpll_d6_d4", "msdcpll_d4",
	"msdcpll_d2", "mainpll_d6_d2", "mainpll_d4_d4", "univpll_d5_d4",
};

static const char * const ufs_parents[] = {
	"clk26m", "mainpll_d4_d4", "mainpll_d4_d8", "univpll_d4_d4",
	"mainpll_d6_d2", "mainpll_d5_d2", "msdcpll_d2",
};

static const char * const aes_ufs_parents[] = {
	"clk26m", "mainpll_d4", "mainpll_d4_d2", "mainpll_d6",
	"mainpll_d4_d4", "univpll_d4_d2", "univpll_d6",
};

static const char * const axi_parents[] = {
	"clk26m", "mainpll_d4_d4", "mainpll_d7_d2", "mainpll_d4_d2",
	"mainpll_d5_d2", "mainpll_d6_d2", "osc_d4",
};
static const char * const pwrap_parents[] = {
	"osc_d10", "clk26m", "osc_d4", "osc_d8", "osc_d16",
};

static const char * const mfg_ref_parents[] = {
	"clk26m", "mainpll_d6_d2", "mainpll_d6", "mainpll_d5_d2",
};
static const char * const mfg_parents[] = { "mfg_ref", "mfgpll" };

static const char * const i2c_parents[] = {
	"clk26m", "mainpll_d4_d8", "univpll_d5_d4",
};

static const char * const audio_parents[] = {
	"clk26m",
	"mainpll_d5_d8",
	"mainpll_d7_d8",
	"mainpll_d4_d16"
};
static const char * const aud_intbus_parents[] = {
	"clk26m",
	"mainpll_d4_d4",
	"mainpll_d7_d4"
};
static const char * const aud_engen1_parents[] = {
	"clk26m",
	"apll1_d2",
	"apll1_d4",
	"apll1_d8"
};
static const char * const aud_engen2_parents[] = {
	"clk26m",
	"apll2_d2",
	"apll2_d4",
	"apll2_d8"
};
static const char * const aud_1_parents[] = {
	"clk26m",
	"apll1"
};
static const char * const aud_2_parents[] = {
	"clk26m",
	"apll2"
};
static const char * const audio_h_parents[] = {
	"clk26m",
	"univpll_d7",
	"apll1",
	"apll2"
};

static const char * const camtg_parents[] = {
	"clk26m", "cam24", "cam52", "cam48", "cam26", "cam13", "cam12", "cam6",
};
static const char * const cam_parents[] = {
	"clk26m", "mainpll_d4", "mmpll_d6", "univpll_d4", "univpll_d5",
	"univpll_d6", "mmpll_d7", "univpll_d4_d2", "mainpll_d4_d2", "npupll_ck",
};
static const char * const img1_parents[] = {
	"clk26m", "univpll_d4", "tvdpll_ck", "mainpll_d4", "univpll_d5", "mmpll_d6",
	"univpll_d6", "mainpll_d6", "mmpll_d4_d2", "mainpll_d4_d2", "mmpll_d6_d2", "mmpll_d5_d2",
};
static const char * const seninf_parents[] = {
	"clk26m", "univpll_d4_d4", "univpll_d6_d2", "univpll_d4_d2",
	"npupll_ck", "mmpll_d7", "mmpll_d6", "univpll_d5",
};
static DEFINE_SPINLOCK(top_lock);
static const struct mtk_mux top_muxes[] = {
	MUX_CLR_SET_UPD(CLK_TOP_MFG, "mfg_sel", mfg_parents,
			0x50, 0x54, 0x58, 18, 1, 0, -1),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_MFG_REF, "mfg_ref", mfg_ref_parents,
			     0x50, 0x54, 0x58, 16, 2, 23, 4, 18),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_CAMTG, "camtg", camtg_parents,
			     0x50, 0x54, 0x58, 24, 3, 31, 4, 19),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_CAMTG2, "camtg2", camtg_parents,
			     0x60, 0x64, 0x68, 0, 3, 7, 4, 20),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_CAM, "cam_sel", cam_parents,
			     0x30, 0x34, 0x38, 16, 4, 23, 4, 10),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_IMG1, "img1_sel", img1_parents,
			     0x20, 0x24, 0x28, 16, 4, 23, 4, 6),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_SENINF, "seninf_sel", seninf_parents,
			     0xb0, 0xb4, 0xb8, 16, 3, 23, 8, 11),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_SENINF1, "seninf1_sel", seninf_parents,
			     0xb0, 0xb4, 0xb8, 24, 3, 31, 8, 12),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_I2C, "i2c_sel", i2c_parents,
			     0xb0, 0xb4, 0xb8, 8, 2, 15, 8, 10),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_AUDIO, "audio_ck", audio_parents,
			     0x80, 0x84, 0x88, 24, 2, 31, 8, 0),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_AUD_INTBUS, "aud_intbus_ck", aud_intbus_parents,
			     0x90, 0x94, 0x98, 0, 2, 7, 8, 1),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_AUD_ENGEN1, "aud_engen1_ck", aud_engen1_parents,
			     0xd0, 0xd4, 0xd8, 0, 2, 7, 8, 17),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_AUD_ENGEN2, "aud_engen2_ck", aud_engen2_parents,
			     0xd0, 0xd4, 0xd8, 8, 2, 15, 8, 18),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_AUD_1, "aud_1_ck", aud_1_parents,
			     0xe0, 0xe4, 0xe8, 0, 1, 7, 8, 21),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_AUD_2, "aud_2_ck", aud_2_parents,
			     0xe0, 0xe4, 0xe8, 8, 1, 15, 8, 22),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_AUDIO_H, "audio_h_ck", audio_h_parents,
			     0x100, 0x104, 0x108, 0, 2, 7, 8, 29),
	MUX_CLR_SET_UPD(CLK_TOP_AXI, "axi_ck", axi_parents,
			0x10, 0x14, 0x18, 0, 3, 4, 0),
	MUX_CLR_SET_UPD(CLK_TOP_PWRAP, "pwrap_ck", pwrap_parents,
			0x90, 0x94, 0x98, 8, 3, 8, 2),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_USB_SEL, "usb_sel", usb_parents,
			     0xa0, 0xa4, 0xa8, 24, 2, 31, 0x8, 8),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_SPI_SEL, "spi_sel", spi_parents,
			     0x70, 0x74, 0x78, 16, 3, 23, 0x4, 26),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_UFS_SEL, "ufs_ck", ufs_parents,
			     0xd0, 0xd4, 0xd8, 24, 3, 31, 0x8, 20),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_AES_UFSFDE_SEL, "aes_ufsfde_ck", aes_ufs_parents,
			     0xd0, 0xd4, 0xd8, 16, 3, 23, 0x8, 19),
};

/* Park the GPU on the reference clock while MFGPLL is retuned, then always
 * reconnect mfg_pll_sel to mfgpll. The generic notifier restores its saved
 * parent index; on MT6789 that index can be read after the mux has already
 * been parked, leaving the hardware permanently on the 364 MHz reference
 * even though CCF reports the requested PLL rate.
 */
struct mt6789_mfg_notifier {
	struct notifier_block nb;
	struct clk *clk;
	struct clk_hw *mux;
	unsigned int parked;
};

static int mt6789_mfg_rate_notify(struct notifier_block *nb,
				   unsigned long event, void *data)
{
	struct mt6789_mfg_notifier *state =
		container_of(nb, struct mt6789_mfg_notifier, nb);
	struct clk_notifier_data *change = data;
	int ret;

	if (change->clk != state->clk)
		return NOTIFY_DONE;

	switch (event) {
	case PRE_RATE_CHANGE:
		if (!state->parked++) {
			ret = top_muxes[0].ops->set_parent(state->mux, 0);
			if (ret) {
				state->parked--;
				return notifier_from_errno(ret);
			}
		}
		break;
	case POST_RATE_CHANGE:
	case ABORT_RATE_CHANGE:
		if (state->parked && !--state->parked) {
			ret = top_muxes[0].ops->set_parent(state->mux, 1);
			if (ret)
				return notifier_from_errno(ret);
		}
		break;
	default:
		return NOTIFY_DONE;
	}
	return NOTIFY_OK;
}

static int mfg_notifier(struct device *dev, struct clk *clk)
{
	struct mt6789_mfg_notifier *state;

	state = devm_kzalloc(dev, sizeof(*state), GFP_KERNEL);
	if (!state)
		return -ENOMEM;
	state->clk = clk;
	state->mux = __clk_get_hw(clk);
	state->nb.notifier_call = mt6789_mfg_rate_notify;
	return devm_clk_notifier_register(dev, clk, &state->nb);
}

static const struct mtk_clk_desc top_desc = {
	.clk_notifier_func = mfg_notifier,
	.mfg_clk_idx = CLK_TOP_MFG,
	.fixed_clks = top_fixed,
	.num_fixed_clks = ARRAY_SIZE(top_fixed),
	.factor_clks = top_factors,
	.num_factor_clks = ARRAY_SIZE(top_factors),
	.mux_clks = top_muxes,
	.num_mux_clks = ARRAY_SIZE(top_muxes),
	.clk_lock = &top_lock,
};

static const struct mtk_gate_regs infra0 = {
	.set_ofs = 0x80, .clr_ofs = 0x84, .sta_ofs = 0x90,
};
static const struct mtk_gate_regs infra3 = {
	.set_ofs = 0xc0, .clr_ofs = 0xc4, .sta_ofs = 0xc8,
};
static const struct mtk_gate_regs infra5 = {
	.set_ofs = 0xd0, .clr_ofs = 0xd4, .sta_ofs = 0xd8,
};

static const struct mtk_gate_regs infra1 = {
	.set_ofs = 0x88,
	.clr_ofs = 0x8c,
	.sta_ofs = 0x94,
};

static const struct mtk_gate_regs infra2 = {
	.set_ofs = 0xa4,
	.clr_ofs = 0xa8,
	.sta_ofs = 0xac,
};

#define GATE_INFRA2(id, name, parent, bit) \
	GATE_MTK(id, name, parent, &infra2, bit, &mtk_clk_gate_ops_setclr)

static const struct mtk_gate infra_clks[] = {
	GATE_MTK(CLK_INFRA_AUDIO, "infra_audio", "axi_ck", &infra1, 25,
		 &mtk_clk_gate_ops_setclr),
	GATE_INFRA2(CLK_INFRA_AUDIO_26M, "infra_audio_26m", "clk26m", 4),
	GATE_MTK(CLK_INFRA_I2C, "infra_i2c", "i2c_sel", &infra0, 11,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(CLK_INFRA_THERM, "infra_therm", "axi_ck", &infra0, 10,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK_FLAGS(CLK_INFRA_PMIC_AP, "infra_pmic_ap", "pwrap_ck", &infra0, 1,
		       &mtk_clk_gate_ops_setclr, CLK_IS_CRITICAL),
	GATE_MTK_FLAGS(CLK_INFRA_PMIC_TMR, "infra_pmic_tmr", "pwrap_ck", &infra0, 0,
		       &mtk_clk_gate_ops_setclr, CLK_IS_CRITICAL),
	GATE_MTK(CLK_INFRA_BTIF, "infra_btif", "axi_ck", &infra0, 31,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(CLK_INFRA_APDMA_BUS, "infra_apdma_bus", "axi_ck", &infra0, 12,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(CLK_INFRA_AP_DMA, "infra_ap_dma", "infra_apdma_bus", &infra5, 31,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(CLK_INFRA_CCIF4_AP, "infra_ccif4_ap", "axi_ck", &infra3, 28,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(CLK_INFRA_SPI0, "infra_spi0", "spi_sel", &infra1, 1,
		 &mtk_clk_gate_ops_setclr),
	GATE_INFRA2(CLK_INFRA_SPI2, "infra_spi2", "spi_sel", 9),
	GATE_INFRA2(CLK_INFRA_SSUSB, "infra_ssusb", "usb_sel", 1),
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

static const struct mtk_gate_regs impc_regs = {
	.set_ofs = 0xe08, .clr_ofs = 0xe04, .sta_ofs = 0xe00,
};
static const struct mtk_gate impw_clks[] = {
	GATE_MTK(0, "impw_i2c0", "infra_i2c", &impc_regs, 0, &mtk_clk_gate_ops_setclr),
};
static const struct mtk_clk_desc impw_desc = {
	.clks = impw_clks, .num_clks = ARRAY_SIZE(impw_clks),
};
static const struct mtk_gate impc_clks[] = {
	GATE_MTK(CLK_IMPC_I2C3, "impc_i2c3", "infra_i2c", &impc_regs, 0,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(CLK_IMPC_I2C5, "impc_i2c5", "infra_i2c", &impc_regs, 1,
		 &mtk_clk_gate_ops_setclr),
	GATE_MTK(CLK_IMPC_I2C6, "impc_i2c6", "infra_i2c", &impc_regs, 2,
		 &mtk_clk_gate_ops_setclr),
};
static const struct mtk_clk_desc impc_desc = {
	.clks = impc_clks,
	.num_clks = ARRAY_SIZE(impc_clks),
};

static const struct mtk_gate_regs afe_regs[] = {
	{ .sta_ofs = 0 }, { .sta_ofs = 4 },
};
static const struct mtk_gate afe_clks[] = {
	GATE_MTK_FLAGS(CLK_AFE_AFE, "afe_afe", "audio_ck", &afe_regs[0], 2,
		       &mtk_clk_gate_ops_no_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(CLK_AFE_22M, "afe_22m", "aud_engen1_ck", &afe_regs[0], 8,
		       &mtk_clk_gate_ops_no_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(CLK_AFE_24M, "afe_24m", "aud_engen2_ck", &afe_regs[0], 9,
		       &mtk_clk_gate_ops_no_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(CLK_AFE_APLL2_TUNER, "afe_apll2_tuner", "aud_engen2_ck", &afe_regs[0], 18,
		       &mtk_clk_gate_ops_no_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(CLK_AFE_APLL_TUNER, "afe_apll_tuner", "aud_engen1_ck", &afe_regs[0], 19,
		       &mtk_clk_gate_ops_no_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(CLK_AFE_ADC, "afe_adc", "audio_ck", &afe_regs[0], 24,
		       &mtk_clk_gate_ops_no_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(CLK_AFE_DAC, "afe_dac", "audio_ck", &afe_regs[0], 25,
		       &mtk_clk_gate_ops_no_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(CLK_AFE_DAC_PREDIS, "afe_dac_predis", "audio_ck", &afe_regs[0], 26,
		       &mtk_clk_gate_ops_no_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(CLK_AFE_TML, "afe_tml", "audio_ck", &afe_regs[0], 27,
		       &mtk_clk_gate_ops_no_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(CLK_AFE_NLE, "afe_nle", "audio_ck", &afe_regs[0], 28,
		       &mtk_clk_gate_ops_no_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(CLK_AFE_I2S1_BCLK, "afe_i2s1_bclk", "audio_ck", &afe_regs[1], 4,
		       &mtk_clk_gate_ops_no_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(CLK_AFE_I2S2_BCLK, "afe_i2s2_bclk", "audio_ck", &afe_regs[1], 5,
		       &mtk_clk_gate_ops_no_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(CLK_AFE_I2S3_BCLK, "afe_i2s3_bclk", "audio_ck", &afe_regs[1], 6,
		       &mtk_clk_gate_ops_no_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(CLK_AFE_I2S4_BCLK, "afe_i2s4_bclk", "audio_ck", &afe_regs[1], 7,
		       &mtk_clk_gate_ops_no_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(CLK_AFE_GENERAL3_ASRC, "afe_general3_asrc", "audio_ck", &afe_regs[1], 11,
		       &mtk_clk_gate_ops_no_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(CLK_AFE_CONNSYS_I2S_ASRC, "afe_connsys_i2s_asrc", "audio_ck", &afe_regs[1], 12,
		       &mtk_clk_gate_ops_no_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(CLK_AFE_GENERAL1_ASRC, "afe_general1_asrc", "audio_ck", &afe_regs[1], 13,
		       &mtk_clk_gate_ops_no_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(CLK_AFE_GENERAL2_ASRC, "afe_general2_asrc", "audio_ck", &afe_regs[1], 14,
		       &mtk_clk_gate_ops_no_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(CLK_AFE_DAC_HIRES, "afe_dac_hires", "audio_h_ck", &afe_regs[1], 15,
		       &mtk_clk_gate_ops_no_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(CLK_AFE_ADC_HIRES, "afe_adc_hires", "audio_h_ck", &afe_regs[1], 16,
		       &mtk_clk_gate_ops_no_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(CLK_AFE_ADC_HIRES_TML, "afe_adc_hires_tml", "audio_h_ck", &afe_regs[1], 17,
		       &mtk_clk_gate_ops_no_setclr, CLK_IGNORE_UNUSED),
};
static const struct mtk_clk_desc afe_desc = {
	.need_runtime_pm = true,
	.clks = afe_clks, .num_clks = ARRAY_SIZE(afe_clks),
};
static const struct mtk_gate impn_clks[] = {
	GATE_MTK(0, "impn_i2c7", "infra_i2c", &impc_regs, 0, &mtk_clk_gate_ops_setclr),
};
static const struct mtk_clk_desc impn_desc = {
	.clks = impn_clks, .num_clks = ARRAY_SIZE(impn_clks),
};

static const struct mtk_gate_regs cam_regs = { .set_ofs = 4, .clr_ofs = 8, .sta_ofs = 0 };
static const struct mtk_gate_regs mm_regs = { .set_ofs = 0x104, .clr_ofs = 0x108, .sta_ofs = 0x100 };
static const struct mtk_gate impen_clks[] = {
	GATE_MTK_FLAGS(0, "impen_gate1", "infra_i2c", &impc_regs, 1,
		       &mtk_clk_gate_ops_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(1, "impen_gate2", "infra_i2c", &impc_regs, 2,
		       &mtk_clk_gate_ops_setclr, CLK_IGNORE_UNUSED),
};
static const struct mtk_clk_desc impen_desc = {
	.clks = impen_clks, .num_clks = ARRAY_SIZE(impen_clks),
};
static const struct mtk_gate cam_clks[] = {
	GATE_MTK_FLAGS(0, "cam_gate0", "cam_sel", &cam_regs, 0,
		       &mtk_clk_gate_ops_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(1, "cam_gate2", "cam_sel", &cam_regs, 2,
		       &mtk_clk_gate_ops_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(2, "cam_gate6", "cam_sel", &cam_regs, 6,
		       &mtk_clk_gate_ops_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(3, "cam_gate7", "cam_sel", &cam_regs, 7,
		       &mtk_clk_gate_ops_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(4, "cam_gate8", "cam_sel", &cam_regs, 8,
		       &mtk_clk_gate_ops_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(5, "cam_gate10", "cam_sel", &cam_regs, 10,
		       &mtk_clk_gate_ops_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(6, "cam_gate11", "cam_sel", &cam_regs, 11,
		       &mtk_clk_gate_ops_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(7, "cam_gate12", "cam_sel", &cam_regs, 12,
		       &mtk_clk_gate_ops_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(8, "cam_gate19", "cam_sel", &cam_regs, 19,
		       &mtk_clk_gate_ops_setclr, CLK_IGNORE_UNUSED),
};
static const struct mtk_clk_desc cam_desc = {
	.need_runtime_pm = true,
	.clks = cam_clks, .num_clks = ARRAY_SIZE(cam_clks),
};
static const struct mtk_gate rawb_clks[] = {
	GATE_MTK_FLAGS(0, "rawb_gate0", "cam_sel", &cam_regs, 0,
		       &mtk_clk_gate_ops_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(1, "rawb_gate1", "cam_sel", &cam_regs, 1,
		       &mtk_clk_gate_ops_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(2, "rawb_gate2", "cam_sel", &cam_regs, 2,
		       &mtk_clk_gate_ops_setclr, CLK_IGNORE_UNUSED),
};
static const struct mtk_clk_desc rawb_desc = {
	.need_runtime_pm = true,
	.clks = rawb_clks, .num_clks = ARRAY_SIZE(rawb_clks),
};
static const struct mtk_gate img_clks[] = {
	GATE_MTK_FLAGS(0, "img_gate0", "img1_sel", &cam_regs, 0,
		       &mtk_clk_gate_ops_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(1, "img_gate1", "img1_sel", &cam_regs, 1,
		       &mtk_clk_gate_ops_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(2, "img_gate2", "img1_sel", &cam_regs, 2,
		       &mtk_clk_gate_ops_setclr, CLK_IGNORE_UNUSED),
	GATE_MTK_FLAGS(3, "img_gate12", "img1_sel", &cam_regs, 12,
		       &mtk_clk_gate_ops_setclr, CLK_IGNORE_UNUSED),
};
static const struct mtk_clk_desc img_desc = {
	.need_runtime_pm = true,
	.clks = img_clks, .num_clks = ARRAY_SIZE(img_clks),
};
static const struct mtk_gate smi_clks[] = {
	GATE_MTK_FLAGS(0, "smi_gate11", "clk26m", &mm_regs, 11,
		       &mtk_clk_gate_ops_setclr, CLK_IS_CRITICAL),
	GATE_MTK_FLAGS(1, "smi_gate17", "clk26m", &mm_regs, 17,
		       &mtk_clk_gate_ops_setclr, CLK_IS_CRITICAL),
	GATE_MTK_FLAGS(2, "smi_gate22", "clk26m", &mm_regs, 22,
		       &mtk_clk_gate_ops_setclr, CLK_IS_CRITICAL),
	GATE_MTK_FLAGS(3, "smi_gate24", "clk26m", &mm_regs, 24,
		       &mtk_clk_gate_ops_setclr, CLK_IS_CRITICAL),
};
static const struct mtk_clk_desc smi_desc = {
	.clks = smi_clks, .num_clks = ARRAY_SIZE(smi_clks),
};

static const struct of_device_id mt6789_infra_of_match[] = {
	{ .compatible = "mediatek,mt6789-impen-clock", .data = &impen_desc },
	{ .compatible = "mediatek,mt6789-cam-clock", .data = &cam_desc },
	{ .compatible = "mediatek,mt6789-rawb-clock", .data = &rawb_desc },
	{ .compatible = "mediatek,mt6789-img-clock", .data = &img_desc },
	{ .compatible = "mediatek,mt6789-smi-clock", .data = &smi_desc },
	{ .compatible = "mediatek,mt6789-afe", .data = &afe_desc },
	{ .compatible = "mediatek,mt6789-imp-iic-wrap-n", .data = &impn_desc },
	{ .compatible = "mediatek,mt6789-imp-iic-wrap-w", .data = &impw_desc },
	{ .compatible = "mediatek,mt6789-imp-iic-wrap-c", .data = &impc_desc },
	{ .compatible = "mediatek,mt6789-topckgen", .data = &top_desc },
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

MODULE_DESCRIPTION("MediaTek MT6789 peripheral clocks");
MODULE_LICENSE("GPL");
