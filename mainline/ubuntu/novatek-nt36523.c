// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * SPI driver for the Redmi Pad NT36523 touch controller.
 * Protocol from the Novatek and Xiaomi Android nt36523 driver.
 * Copyright (C) 2010 - 2018 Novatek, Inc.
 * Copyright (C) 2022 XiaoMi, Inc.
 *
 * The panel is already running at handoff. Never toggle its shared reset
 * line. Both dies boot from volatile SRAM. No flash commands are used.
 */
#include <drm/drm_panel.h>
#include <linux/delay.h>
#include <linux/firmware.h>
#include <linux/input/mt.h>
#include <linux/input/touchscreen.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pm.h>
#include <linux/spi/spi.h>
#include <linux/unaligned.h>

#include "novatek-nt36523.h"

#define NVT_CHIP_ID		0x3f004
#define NVT_CHIP_ID_OLD		0x1f64e
#define NVT_SW_RESET		0x3f0fe
#define NVT_FAST_READ		0x3f310
#define NVT_ENG_RESET		0x7fff80
#define NVT_CRC_ENABLE		0x3f30e
#define NVT_BOOT_READY		0x3f10d
#define NVT_AUTO_COPY		0x3f7e8
#define NVT_DMA_STATUS		0x3f7f1
#define NVT_HOST_CMD		(NT36523_EVENT + 0x50)
#define NVT_RESET_STATUS	(NT36523_EVENT + 0x60)
#define NVT_FW_INFO		(NT36523_EVENT + 0x78)
#define NVT_CHUNK		4096

struct nt36523 {
	struct spi_device *spi;
	struct input_dev *input;
	struct touchscreen_properties prop;
	const struct firmware *fw;
	struct nt36523_section section[4];
	u8 *tx;
	u8 *rx;
	u8 wdt_count;
	unsigned long next_recovery;
	struct drm_panel_follower follower;
	bool resume_pending;
	bool panel_off;
};

/* All I/O is synchronous, serialized by probe, the oneshot IRQ or PM.
 * Use separate DMA-capable buffers also for short full-duplex commands.
 */
static int nvt_xfer(struct nt36523 *ts, size_t len)
{
	struct spi_transfer xfer = {
		.tx_buf = ts->tx,
		.rx_buf = ts->rx,
		.len = len,
	};

	return spi_sync_transfer(ts->spi, &xfer, 1);
}

static int nvt_page(struct nt36523 *ts, u32 addr)
{
	ts->tx[0] = 0xff;
	ts->tx[1] = addr >> 15;
	ts->tx[2] = addr >> 7;
	return nvt_xfer(ts, 3);
}

static int nvt_read(struct nt36523 *ts, u32 addr, void *buf, size_t len)
{
	int ret;

	if (len > NVT_CHUNK)
		return -EINVAL;
	ret = nvt_page(ts, addr);
	if (ret)
		return ret;
	ts->tx[0] = addr & 0x7f;
	memset(ts->tx + 1, 0, len + 1);
	ret = nvt_xfer(ts, len + 2);
	if (!ret)
		memcpy(buf, ts->rx + 2, len);
	return ret;
}

static int nvt_write(struct nt36523 *ts, u32 addr, const void *buf, size_t len)
{
	int ret;

	if (len > NVT_CHUNK)
		return -EINVAL;
	ret = nvt_page(ts, addr);
	if (ret)
		return ret;
	ts->tx[0] = (addr & 0x7f) | 0x80;
	memcpy(ts->tx + 1, buf, len);
	return nvt_xfer(ts, len + 1);
}

static int nvt_write_u8(struct nt36523 *ts, u32 addr, u8 val)
{
	return nvt_write(ts, addr, &val, 1);
}

static int nvt_bootloader(struct nt36523 *ts)
{
	int ret = nvt_write_u8(ts, NVT_SW_RESET, 0x69);

	if (ret)
		return ret;
	usleep_range(5000, 6000);
	return nvt_write_u8(ts, NVT_FAST_READ, 0);
}

static int nvt_identify(struct nt36523 *ts)
{
	u8 id[6];
	int ret, attempt;

	ret = nvt_write_u8(ts, NVT_ENG_RESET, 0x5a);
	if (ret)
		return ret;
	msleep(11);
	for (attempt = 0; attempt < 10; attempt++) {
		u32 addr = attempt < 5 ? NVT_CHIP_ID : NVT_CHIP_ID_OLD;

		ret = nvt_bootloader(ts);
		if (!ret)
			ret = nvt_read(ts, addr, id, sizeof(id));
		if (!ret) {
			if (id[3] == 0x23 && id[4] == 0x65 && id[5] == 3) {
				dev_info(&ts->spi->dev, "NT36523 detected at %#x\n", addr);
				return 0;
			}
			if (attempt == 4 || attempt == 9)
				dev_warn(&ts->spi->dev, "trim at %#x: %3ph\n", addr, id + 3);
		}
		msleep(10);
	}
	return ret ?: -ENODEV;
}

static int nvt_crc_bank(struct nt36523 *ts, unsigned int bank)
{
	const struct nt36523_section *s = &ts->section[bank];
	u8 buf[4];
	int ret;

	put_unaligned_le24(s->address, buf);
	ret = nvt_write(ts, bank ? 0x3f12c : 0x3f128, buf, 3);
	if (ret)
		return ret;
	put_unaligned_le24(s->length, buf);
	ret = nvt_write(ts, bank ? 0x3f130 : 0x3f118, buf, 3);
	if (ret)
		return ret;
	put_unaligned_le32(s->crc, buf);
	return nvt_write(ts, bank ? 0x3f104 : 0x3f100, buf, 4);
}

static int nvt_copy_sram(struct nt36523 *ts)
{
	const struct nt36523_section *s;
	unsigned int i, pos, len;
	int ret;
	u8 status;

	ret = nvt_write_u8(ts, NVT_AUTO_COPY, 0x69);
	if (ret)
		return ret;
	for (i = 0; i < ARRAY_SIZE(ts->section); i++) {
		s = &ts->section[i];
		for (pos = 0; pos <= s->length; pos += len) {
			len = min_t(u32, NVT_CHUNK, s->length + 1 - pos);
			ret = nvt_write(ts, s->address + pos,
					ts->fw->data + s->offset + pos, len);
			if (ret)
				return ret;
		}
	}
	for (i = 0; i < 200; i++) {
		ret = nvt_read(ts, NVT_DMA_STATUS, &status, 1);
		if (ret || !status)
			return ret;
		usleep_range(1000, 1500);
	}
	return -ETIMEDOUT;
}

static int nvt_start(struct nt36523 *ts)
{
	u8 val, info[38];
	int ret, i;

	ret = nvt_bootloader(ts);
	if (ret)
		return ret;
	ret = nvt_crc_bank(ts, 0);
	if (ret)
		return ret;
	ret = nvt_crc_bank(ts, 1);
	if (ret)
		return ret;
	ret = nvt_copy_sram(ts);
	if (ret)
		return ret;
	ret = nvt_read(ts, NVT_CRC_ENABLE, &val, 1);
	if (ret)
		return ret;
	ret = nvt_write_u8(ts, NVT_CRC_ENABLE, val | BIT(7));
	if (ret)
		return ret;
	ret = nvt_write_u8(ts, NVT_RESET_STATUS, 0);
	if (ret)
		return ret;
	ret = nvt_write_u8(ts, NVT_HOST_CMD, 0xae);
	if (ret)
		return ret;
	ret = nvt_write_u8(ts, NVT_BOOT_READY, 1);
	if (ret)
		return ret;
	for (i = 0; i < 50; i++) {
		usleep_range(10000, 12000);
		ret = nvt_read(ts, NVT_RESET_STATUS, &val, 1);
		if (ret)
			return ret;
		if (val >= 0xa1 && val <= 0xaf)
			break;
	}
	if (i == 50) {
		dev_warn(&ts->spi->dev, "firmware reset status %#x\n", val);
		return -ETIMEDOUT;
	}
	ret = nvt_read(ts, NVT_FW_INFO, info, sizeof(info));
	if (ret)
		return ret;
	if (info[0] + info[1] != 255 || info[0] != ts->fw->data[ts->fw->size - 4096] ||
	    get_unaligned_be16(info + 4) != ts->prop.max_x + 1 ||
	    get_unaligned_be16(info + 6) != ts->prop.max_y + 1)
		return -EBADMSG;

	dev_info(&ts->spi->dev, "firmware %u, %ux%u electrodes, %ux%u pixels\n",
		 info[0], info[2], info[3], ts->prop.max_x + 1, ts->prop.max_y + 1);
	return nvt_page(ts, NT36523_EVENT);
}

static int nvt_boot(struct nt36523 *ts)
{
	int attempt, ret;

	for (attempt = 0; attempt < 3; attempt++) {
		ret = nvt_start(ts);
		if (!ret)
			break;
		dev_warn(&ts->spi->dev, "SRAM boot attempt %d failed: %d\n",
			 attempt + 1, ret);
	}
	return ret;
}

static void nvt_sync(struct nt36523 *ts)
{
	input_mt_sync_frame(ts->input);
	input_sync(ts->input);
}

static irqreturn_t nvt_irq(int irq, void *dev_id)
{
	struct nt36523 *ts = dev_id;
	struct nt36523_contact c;
	const u8 *frame = ts->rx + 2;
	unsigned int i;
	int ret;

	/* The active page is the event buffer after each successful boot. */
	memset(ts->tx, 0, NT36523_FRAME_LEN + 2);
	ret = nvt_xfer(ts, NT36523_FRAME_LEN + 2);
	if (ret) {
		dev_err_ratelimited(&ts->spi->dev, "event read failed: %d\n", ret);
		nvt_sync(ts);
		return IRQ_HANDLED;
	}
	for (i = 0; i < 6; i++)
		if (frame[i] != 0xfd && frame[i] != 0xfe)
			break;
	if (i == 6) {
		if (++ts->wdt_count > 10) {
			ts->wdt_count = 0;
			nvt_sync(ts);
			if (time_before(jiffies, ts->next_recovery))
				return IRQ_HANDLED;
			ts->next_recovery = jiffies + 5 * HZ;
			dev_warn_ratelimited(&ts->spi->dev, "touch watchdog recovery\n");
			if (nvt_boot(ts))
				dev_err_ratelimited(&ts->spi->dev, "touch recovery failed\n");
		}
		return IRQ_HANDLED;
	}
	ts->wdt_count = 0;
	if (!nt36523_valid_frame(frame)) {
		nvt_sync(ts);
		return IRQ_HANDLED;
	}
	for (i = 0; i < NT36523_CONTACTS; i++) {
		if (!nt36523_contact(frame, i, &c) ||
		    c.x > ts->prop.max_x || c.y > ts->prop.max_y)
			continue;
		input_mt_slot(ts->input, c.slot);
		input_mt_report_slot_state(ts->input, MT_TOOL_FINGER, true);
		touchscreen_report_pos(ts->input, &ts->prop, c.x, c.y, true);
		input_report_abs(ts->input, ABS_MT_PRESSURE, c.pressure);
		input_report_abs(ts->input, ABS_MT_TOUCH_MAJOR, c.major);
	}
	nvt_sync(ts);
	return IRQ_HANDLED;
}

static void nvt_release_fw(void *arg)
{
	struct nt36523 *ts = arg;

	release_firmware(ts->fw);
}

/* A sleeping L83 leaves the touch controller at reset state 0xa0.
 * Keep its IRQ masked until video and panel sleep-out have completed.
 * System PM runs with userspace frozen. Panel callbacks are serialized
 * by DRM and may also run during an ordinary DPMS cycle.
 */
static int nvt_restore(struct nt36523 *ts)
{
	int ret;

	if (!ts->resume_pending)
		return 0;
	ret = nvt_boot(ts);
	if (ret)
		return ret;
	ts->wdt_count = 0;
	ts->resume_pending = false;
	enable_irq(ts->spi->irq);
	return 0;
}

static int nvt_panel_disabling(struct drm_panel_follower *follower)
{
	struct nt36523 *ts = container_of(follower, struct nt36523, follower);

	/* The controller emits watchdog frames without the display clock.
	 * Drain the threaded handler before DSI stops. Keep SRAM intact.
	 */
	if (!ts->panel_off && !ts->resume_pending)
		disable_irq(ts->spi->irq);
	ts->panel_off = true;
	ts->wdt_count = 0;
	nvt_sync(ts);
	return 0;
}

static int nvt_panel_enabled(struct drm_panel_follower *follower)
{
	struct nt36523 *ts = container_of(follower, struct nt36523, follower);

	if (ts->panel_off && !ts->resume_pending)
		enable_irq(ts->spi->irq);
	ts->panel_off = false;
	return nvt_restore(ts);
}

static const struct drm_panel_follower_funcs nvt_follower_ops = {
	.panel_disabling = nvt_panel_disabling,
	.panel_enabled = nvt_panel_enabled,
};

static int nvt_probe(struct spi_device *spi)
{
	struct device *dev = &spi->dev;
	struct input_dev *input;
	struct nt36523 *ts;
	const char *name;
	int ret;

	if (spi->irq <= 0)
		return dev_err_probe(dev, -EINVAL, "missing touch IRQ\n");
	ret = device_property_read_string(dev, "firmware-name", &name);
	if (ret)
		return dev_err_probe(dev, ret, "missing panel firmware name\n");
	ts = devm_kzalloc(dev, sizeof(*ts), GFP_KERNEL);
	if (!ts)
		return -ENOMEM;
	ts->tx = devm_kmalloc(dev, NVT_CHUNK + 2, GFP_KERNEL);
	ts->rx = devm_kmalloc(dev, NVT_CHUNK + 2, GFP_KERNEL);
	input = devm_input_allocate_device(dev);
	if (!ts->tx || !ts->rx || !input)
		return -ENOMEM;
	ts->input = input;
	ts->spi = spi;
	spi_set_drvdata(spi, ts);
	spi->bits_per_word = 8;
	ret = spi_setup(spi);
	if (ret)
		return dev_err_probe(dev, ret, "SPI configuration failed\n");

	input->name = "Novatek NT36523";
	input->id.bustype = BUS_SPI;
	input_set_abs_params(input, ABS_MT_POSITION_X, 0, 1199, 0, 0);
	input_set_abs_params(input, ABS_MT_POSITION_Y, 0, 1999, 0, 0);
	input_set_abs_params(input, ABS_MT_PRESSURE, 0, NT36523_MAX_PRESSURE, 0, 0);
	input_set_abs_params(input, ABS_MT_TOUCH_MAJOR, 0, 255, 0, 0);
	/* The input ABI expresses resolution in integer units per mm. */
	input_abs_set_res(input, ABS_MT_POSITION_X, DIV_ROUND_CLOSEST(1200, 139));
	input_abs_set_res(input, ABS_MT_POSITION_Y, DIV_ROUND_CLOSEST(2000, 231));
	touchscreen_parse_properties(input, true, &ts->prop);
	ret = input_mt_init_slots(input, NT36523_CONTACTS, INPUT_MT_DIRECT | INPUT_MT_DROP_UNUSED);
	if (ret)
		return ret;
	ret = request_firmware_direct(&ts->fw, name, dev);
	if (ret)
		return dev_err_probe(dev, ret, "cannot load %s\n", name);
	ret = devm_add_action_or_reset(dev, nvt_release_fw, ts);
	if (ret)
		return ret;
	ret = nt36523_sections(ts->fw->data, ts->fw->size, ts->section);
	if (ret)
		return dev_err_probe(dev, ret, "invalid cascade firmware\n");
	ret = nvt_identify(ts);
	if (ret)
		return dev_err_probe(dev, ret, "NT36523 trim ID not found\n");
	ret = nvt_boot(ts);
	if (ret)
		return dev_err_probe(dev, ret, "firmware startup failed\n");
	ret = input_register_device(input);
	if (ret)
		return ret;
	ts->next_recovery = jiffies;
	ret = devm_request_threaded_irq(dev, spi->irq, NULL, nvt_irq,
					 IRQF_ONESHOT, "nt36523", ts);
	if (ret || !drm_is_panel_follower(dev))
		return ret;
	ts->follower.funcs = &nvt_follower_ops;
	return devm_drm_panel_add_follower(dev, &ts->follower);
}

static int nvt_suspend(struct device *dev)
{
	struct nt36523 *ts = dev_get_drvdata(dev);
	int ret;

	if (ts->resume_pending)
		return 0;
	if (ts->panel_off) {
		ts->resume_pending = true;
		return 0;
	}
	disable_irq(ts->spi->irq);
	nvt_sync(ts);
	ret = nvt_write_u8(ts, NVT_HOST_CMD, 0x11);
	if (ret)
		enable_irq(ts->spi->irq);
	else
		ts->resume_pending = true;
	return ret;
}

static int nvt_resume(struct device *dev)
{
	struct nt36523 *ts = dev_get_drvdata(dev);
	struct drm_panel *panel = ts->follower.panel;

	if (panel && !panel->enabled)
		return 0;
	return nvt_restore(ts);
}
static DEFINE_SIMPLE_DEV_PM_OPS(nvt_pm_ops, nvt_suspend, nvt_resume);

static const struct of_device_id nvt_of_match[] = {
	{ .compatible = "novatek,nt36523" },
	{ }
};
MODULE_DEVICE_TABLE(of, nvt_of_match);

static const struct spi_device_id nvt_ids[] = {
	{ "nt36523" },
	{ }
};
MODULE_DEVICE_TABLE(spi, nvt_ids);

static struct spi_driver nvt_driver = {
	.driver = {
		.name = "novatek-nt36523",
		.of_match_table = nvt_of_match,
		.pm = pm_sleep_ptr(&nvt_pm_ops),
	},
	.probe = nvt_probe,
	.id_table = nvt_ids,
};
module_spi_driver(nvt_driver);

MODULE_FIRMWARE("novatek_nt36523_L83_fw01.bin");
MODULE_FIRMWARE("novatek_nt36523_L83_fw02.bin");
MODULE_DESCRIPTION("Novatek NT36523 SPI touchscreen");
MODULE_LICENSE("GPL");
