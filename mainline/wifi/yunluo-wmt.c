// SPDX-License-Identifier: GPL-2.0-only
/* Integrated MT6789 CONSYS. The WMT core owns the transport for its lifetime. */
#include <linux/of.h>
#include <linux/platform_device.h>
#include "wmt_detect.h"
#include "wmt_dev.h"
#include "wmt_core.h"
#include "wmt_lib.h"
#include "mtk_wcn_consys_hw.h"

static struct platform_device *bt_device;
int gWmtDetectDbgLvl = WMT_DETECT_LOG_INFO;

ENUM_WMT_CHIP_TYPE wmt_detect_get_chip_type(void)
{
	return WMT_CHIP_TYPE_SOC;
}

static int yunluo_start_btif(void)
{
	P_OSAL_OP op;
	int err;

	err = wmt_lib_set_hif(STP_BTIF_FULL | (WMT_FM_COMM << 4));
	if (err)
		return err;

	op = wmt_lib_get_free_op();
	if (!op)
		return -EBUSY;
	op->op.opId = WMT_OPID_HIF_CONF;
	op->op.u4InfoBit = WMT_OP_HIF_BIT;
	memcpy(op->op.au4OpData, wmt_lib_get_hif(), sizeof(WMT_HIF_CONF));
	/* Wait for the WMT thread before publishing either radio. */
	op->signal.timeoutValue = MAX_EACH_WMT_CMD;
	return wmt_lib_put_act_op(op) ? 0 : -EIO;
}

static int __init yunluo_wmt_init(void)
{
	struct platform_device *pdev;
	int err;

	if (!of_machine_is_compatible("xiaomi,yunluo"))
		return -ENODEV;

	err = wmt_plat_consys_hw_init();
	if (err)
		return err;
	pdev = get_consys_device();
	if (!pdev || wmt_plat_get_soc_chipid() != 0x6789) {
		mtk_wcn_consys_hw_deinit();
		return -ENODEV;
	}

	mtk_wcn_wmt_set_chipid(0x6789);
	err = mtk_wcn_common_drv_init();
	if (err)
		return err;
	if (wmt_plat_get_adie_chipid() != 0x6631) {
		err = -ENODEV;
		goto stop;
	}
	err = yunluo_start_btif();
	if (err)
		goto stop;

	bt_device = platform_device_register_data(&pdev->dev, "mt6631-stp",
						  PLATFORM_DEVID_NONE, NULL, 0);
	if (IS_ERR(bt_device)) {
		err = PTR_ERR(bt_device);
		goto stop;
	}
	dev_info(&pdev->dev, "MT6789/MT6631 kernel WMT ready on BTIF\n");
	return 0;
stop:
	mtk_wcn_common_drv_exit();
	return err;
}

static void __exit yunluo_wmt_exit(void)
{
	platform_device_unregister(bt_device);
	mtk_wcn_common_drv_exit();
}

module_init(yunluo_wmt_init);
module_exit(yunluo_wmt_exit);
MODULE_DESCRIPTION("MediaTek MT6789 integrated connectivity manager for Redmi Pad");
MODULE_LICENSE("GPL");
