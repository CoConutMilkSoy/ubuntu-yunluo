// SPDX-License-Identifier: GPL-2.0-only
/* MT6631 on the MT6789 integrated STP/BTIF transport. */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <net/bluetooth/bluetooth.h>
#include <net/bluetooth/hci_core.h>
#include <net/bluetooth/hci_h4.h>

#include "stp_exp.h"
#include "wmt_exp.h"
#include "yunluo-nvdata.h"

#define MTK_SET_BD_ADDR		0xfc1a
#define MTK_SET_RADIO		0xfc79
#define MTK_SET_RADIO_TOTAL	0xfc2d
#define MTK_SET_TX_OFFSET	0xfc93
#define MTK_SET_SLEEP		0xfc7a

/* MT6789/MT6631 layout of the 438-byte Android BT_Addr payload. */
struct mt6631_nvram {
	u8 address[6];
	u8 reserved0[6];
	u8 radio[6];
	u8 sleep[7];
	u8 reserved1[11];
	u8 radio_ext[2];
	u8 reserved2[50];
	u8 tx_offset[96];
	u8 radio_total[254];
};

struct mt6631 {
	struct mt6631_nvram nvram;
	struct hci_dev *hdev;
	struct sk_buff *rx;
	struct sk_buff_head txq;
	struct work_struct tx_work;
	bool running;
	bool resetting;
};

/* STP has one BT channel and its callback API has no context argument.
 * The transport drains callbacks on unregister before the device is freed.
 */
static struct mt6631 *controller;

static int mt6631_event(struct hci_dev *hdev, struct sk_buff *skb)
{
	struct hci_event_hdr *hdr = (void *)skb->data;
	struct hci_ev_cmd_complete *cc = (void *)(hdr + 1);
	struct hci_rp_read_local_ext_features *rp = (void *)(cc + 1);

	/* The 1d ROM reports sync train support but rejects Read Sync Train
	 * Parameters with Unknown HCI Command. Only correct feature page 2.
	 */
	if (skb->len == sizeof(*hdr) + sizeof(*cc) + sizeof(*rp) &&
	    hdr->evt == HCI_EV_CMD_COMPLETE &&
	    le16_to_cpu(cc->opcode) == HCI_OP_READ_LOCAL_EXT_FEATURES &&
	    !rp->status && rp->page == 2 && rp->max_page >= 2)
		rp->features[0] &= ~LMP_SYNC_TRAIN;

	return hci_recv_frame(hdev, skb);
}

static int mt6631_acl(struct hci_dev *hdev, struct sk_buff *skb)
{
	/* MediaTek uses these complete handles for firmware diagnostics. */
	switch (le16_to_cpu(hci_acl_hdr(skb)->handle)) {
	case 0xfc6f:
	case 0x05ff:
	case 0x05fe:
	case 0x2efd:
		return hci_recv_diag(hdev, skb);
	}
	return hci_recv_frame(hdev, skb);
}

static const struct h4_recv_pkt mt6631_packets[] = {
	{ H4_RECV_ACL,   .recv = mt6631_acl },
	{ H4_RECV_SCO,   .recv = hci_recv_frame },
	{ H4_RECV_EVENT, .recv = mt6631_event },
	{ H4_RECV_ISO,   .recv = hci_recv_frame },
};

static void mt6631_rx(u8 *data, int len)
{
	struct mt6631 *bt = controller;
	struct hci_dev *hdev = bt->hdev;

	if (!READ_ONCE(bt->running) || READ_ONCE(bt->resetting) || len <= 0)
		return;

	/* The BTIF parser serializes delivery of STP fragments. */
	hdev->stat.byte_rx += len;
	bt->rx = h4_recv_skb(hdev, NULL, NULL, bt->rx, data, len,
			     mt6631_packets, ARRAY_SIZE(mt6631_packets));
	if (IS_ERR(bt->rx)) {
		hdev->stat.err_rx++;
		bt_dev_err_ratelimited(hdev, "STP receive error %ld", PTR_ERR(bt->rx));
		bt->rx = NULL;
	}
}

static void mt6631_reset(ENUM_WMTDRV_TYPE_T src, ENUM_WMTDRV_TYPE_T dst,
			 ENUM_WMTMSG_TYPE_T type, void *data, u32 size)
{
	struct mt6631 *bt = controller;
	ENUM_WMTRSTMSG_TYPE_T msg;

	if (src != WMTDRV_TYPE_WMT || dst != WMTDRV_TYPE_BT ||
	    type != WMTMSG_TYPE_RESET || !data || size != sizeof(msg))
		return;
	memcpy(&msg, data, sizeof(msg));
	if (msg == WMTRSTMSG_RESET_START)
		WRITE_ONCE(bt->resetting, true);
	else if (msg == WMTRSTMSG_RESET_END || msg == WMTRSTMSG_RESET_END_FAIL)
		hci_reset_dev(bt->hdev);
}

static void mt6631_tx(struct work_struct *work)
{
	struct mt6631 *bt = container_of(work, struct mt6631, tx_work);
	struct hci_dev *hdev = bt->hdev;
	struct sk_buff *skb;

	while ((skb = skb_dequeue(&bt->txq))) {
		unsigned long deadline = jiffies + msecs_to_jiffies(1000);
		int sent = -ESHUTDOWN;

		/* STP may sleep for power management. Zero means the window
		 * is full and no bytes were accepted, so retry the same frame.
		 */
		while (READ_ONCE(bt->running) && !READ_ONCE(bt->resetting)) {
			sent = mtk_wcn_stp_send_data(skb->data, skb->len, BT_TASK_INDX);
			if (sent || time_after_eq(jiffies, deadline))
				break;
			usleep_range(1500, 2500);
		}
		if (sent == skb->len) {
			hdev->stat.byte_tx += sent;
			switch (hci_skb_pkt_type(skb)) {
			case HCI_COMMAND_PKT:
				hdev->stat.cmd_tx++;
				break;
			case HCI_ACLDATA_PKT:
				hdev->stat.acl_tx++;
				break;
			case HCI_SCODATA_PKT:
				hdev->stat.sco_tx++;
				break;
			}
		} else if (READ_ONCE(bt->running) && !READ_ONCE(bt->resetting)) {
			hdev->stat.err_tx++;
			bt_dev_err_ratelimited(hdev, "STP send failed (%d/%u)", sent, skb->len);
			hci_reset_dev(hdev);
		}
		kfree_skb(skb);
	}
}

static int mt6631_send(struct hci_dev *hdev, struct sk_buff *skb)
{
	struct mt6631 *bt = hci_get_priv(hdev);

	if (!READ_ONCE(bt->running) || READ_ONCE(bt->resetting))
		return -ENETDOWN;
	if (skb->len > HCI_MAX_FRAME_SIZE)
		return -EMSGSIZE;
	if (skb_cow_head(skb, 1) || skb_linearize(skb))
		return -ENOMEM;
	*(u8 *)skb_push(skb, 1) = hci_skb_pkt_type(skb);
	skb_queue_tail(&bt->txq, skb);
	queue_work(system_highpri_wq, &bt->tx_work);
	return 0;
}

static int mt6631_flush(struct hci_dev *hdev)
{
	struct mt6631 *bt = hci_get_priv(hdev);

	cancel_work_sync(&bt->tx_work);
	skb_queue_purge(&bt->txq);
	return 0;
}

static int mt6631_open(struct hci_dev *hdev)
{
	struct mt6631 *bt = hci_get_priv(hdev);

	if (!mtk_wcn_wmt_func_on(WMTDRV_TYPE_BT))
		return -EIO;
	if (!mtk_wcn_stp_is_ready() ||
	    !mtk_wcn_wmt_msgcb_reg(WMTDRV_TYPE_BT, mt6631_reset))
		goto power_off;
	if (mtk_wcn_stp_register_if_rx(mt6631_rx)) {
		mtk_wcn_wmt_msgcb_unreg(WMTDRV_TYPE_BT);
		goto power_off;
	}

	WRITE_ONCE(bt->resetting, false);
	WRITE_ONCE(bt->running, true);
	mtk_wcn_stp_set_bluez(1);
	return 0;

power_off:
	mtk_wcn_wmt_func_off(WMTDRV_TYPE_BT);
	return -EIO;
}

static int mt6631_close(struct hci_dev *hdev)
{
	struct mt6631 *bt = hci_get_priv(hdev);

	WRITE_ONCE(bt->running, false);
	mtk_wcn_stp_set_bluez(0);
	mtk_wcn_stp_register_if_rx(NULL);
	mtk_wcn_wmt_msgcb_unreg(WMTDRV_TYPE_BT);
	mt6631_flush(hdev);
	kfree_skb(bt->rx);
	bt->rx = NULL;
	if (!READ_ONCE(bt->resetting) && !mtk_wcn_wmt_func_off(WMTDRV_TYPE_BT))
		return -EIO;
	return 0;
}

static int mt6631_command(struct hci_dev *hdev, u16 opcode, const void *data, u8 len)
{
	int err = __hci_cmd_sync_status(hdev, opcode, len, data, HCI_INIT_TIMEOUT);

	if (err)
		bt_dev_err(hdev, "Factory setup command 0x%04x failed (%d)", opcode, err);
	return err > 0 ? -EIO : err;
}

static int mt6631_setup(struct hci_dev *hdev)
{
	struct mt6631 *bt = hci_get_priv(hdev);
	const struct mt6631_nvram *nv = &bt->nvram;
	u8 total[1 + sizeof(nv->radio_total)] = {};
	u8 radio[sizeof(nv->radio) + sizeof(nv->radio_ext)];
	bdaddr_t addr;
	int err;

	/* NVDATA stores the address in display order. The remaining fields
	 * are already in the byte order expected by the controller.
	 */
	baswap(&addr, (const bdaddr_t *)nv->address);
	err = mt6631_command(hdev, MTK_SET_BD_ADDR, &addr, sizeof(addr));
	if (err)
		return err;
	memcpy(radio, nv->radio, sizeof(nv->radio));
	memcpy(radio + sizeof(nv->radio), nv->radio_ext, sizeof(nv->radio_ext));
	err = mt6631_command(hdev, MTK_SET_RADIO, radio, sizeof(radio));
	if (err)
		return err;
	memcpy(total + 1, nv->radio_total, sizeof(nv->radio_total));
	err = mt6631_command(hdev, MTK_SET_RADIO_TOTAL, total, sizeof(total));
	if (err)
		return err;
	err = mt6631_command(hdev, MTK_SET_TX_OFFSET, nv->tx_offset, sizeof(nv->tx_offset));
	if (err)
		return err;

	/* HCI core follows setup with Reset and reads the public address. */
	return mt6631_command(hdev, MTK_SET_SLEEP, nv->sleep, sizeof(nv->sleep));
}

static int mt6631_post_init(struct hci_dev *hdev)
{
	struct mt6631 *bt = hci_get_priv(hdev);
	bdaddr_t addr;

	baswap(&addr, (const bdaddr_t *)bt->nvram.address);
	if (bacmp(&addr, &hdev->bdaddr)) {
		bt_dev_err(hdev, "Controller did not retain the factory address");
		return -EADDRNOTAVAIL;
	}
	bt_dev_info(hdev, "MT6631 STP factory calibration and BD_ADDR verified");
	return 0;
}

static bool mt6631_wakeup(struct hci_dev *hdev)
{
	/* The CONSYS parent owns BTIF_WAKEUP_IRQ. */
	return device_may_wakeup(hdev->dev.parent->parent);
}

static int mt6631_probe(struct platform_device *pdev)
{
	struct hci_dev *hdev;
	struct mt6631 *bt;
	int err;

	if (controller)
		return -EBUSY;
	hdev = hci_alloc_dev_priv(sizeof(*bt));
	if (!hdev)
		return -ENOMEM;
	bt = hci_get_priv(hdev);
	static_assert(sizeof(bt->nvram) == 438);
	err = yunluo_read_nvdata(&pdev->dev, YUNLUO_BT_FILE,
				 (u8 *)&bt->nvram, sizeof(bt->nvram), 0);
	if (err)
		goto free_dev;
	bt->hdev = hdev;
	INIT_WORK(&bt->tx_work, mt6631_tx);
	skb_queue_head_init(&bt->txq);

	SET_HCIDEV_DEV(hdev, &pdev->dev);
	hdev->bus = HCI_IPC;
	hdev->manufacturer = 70;
	hdev->open = mt6631_open;
	hdev->close = mt6631_close;
	hdev->flush = mt6631_flush;
	hdev->setup = mt6631_setup;
	hdev->post_init = mt6631_post_init;
	hdev->wakeup = mt6631_wakeup;
	hdev->send = mt6631_send;
	hci_set_quirk(hdev, HCI_QUIRK_NON_PERSISTENT_SETUP);
	/* MT6631 1d otherwise limits some headsets to ~12 KiB/s, starving A2DP. */
	hci_set_quirk(hdev, HCI_QUIRK_SET_ACL_PKT_TYPE);

	controller = bt;
	err = hci_register_dev(hdev);
	if (err < 0) {
		controller = NULL;
		goto free_dev;
	}
	platform_set_drvdata(pdev, hdev);
	return 0;

free_dev:
	hci_free_dev(hdev);
	return err;
}

static void mt6631_remove(struct platform_device *pdev)
{
	struct hci_dev *hdev = platform_get_drvdata(pdev);

	hci_unregister_dev(hdev);
	controller = NULL;
	hci_free_dev(hdev);
}

static struct platform_driver mt6631_driver = {
	.probe = mt6631_probe,
	.remove = mt6631_remove,
	.driver.name = "mt6631-stp",
};
module_platform_driver(mt6631_driver);

MODULE_ALIAS("platform:mt6631-stp");
MODULE_FIRMWARE(YUNLUO_BT_FILE);
MODULE_DESCRIPTION("MediaTek MT6631 Bluetooth over MT6789 STP");
MODULE_LICENSE("GPL");
