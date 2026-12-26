/* SPDX-License-Identifier: GPL-2.0-only */
/* ROM 1d is the MT6631 revision fitted to this MT6789 board. */
#include <crypto/sha2.h>
#include <linux/hex.h>

struct yunluo_rom {
	const char *name;
	const char *digest;
};

static const struct yunluo_rom yunluo_roms[WMTDRV_TYPE_ANT] = {
	[WMTDRV_TYPE_BT] = {
		"soc2_2_ram_bt_1d_1_hdr.bin",
		"3234ab34b2b31f41f95d374346c5679c916e21fcc80be2ea526ff5d3a2097d69",
	},
	[WMTDRV_TYPE_WIFI] = {
		"soc2_2_ram_wifi_1d_1_hdr.bin",
		"8b5e8b54782568f3f10cdb484db0c83f1256c0222b917a9aec0b68dff215beea",
	},
	[WMTDRV_TYPE_WMT] = {
		"soc2_2_ram_mcu_1d_1_hdr.bin",
		"97c34ee277bb8bf49cc98dc7c7b723c0ca4266fed7b43c35fe01db70da88760c",
	},
};

static int yunluo_check_rom(u32 type, const u8 *data, u32 size)
{
	u8 actual[SHA256_DIGEST_SIZE], expected[SHA256_DIGEST_SIZE];

	if (size <= sizeof(struct wmt_rom_patch) || memcmp(data + 16, "ALPS", 4) ||
	    data[31] != type || hex2bin(expected, yunluo_roms[type].digest, sizeof(expected)))
		return -EINVAL;
	sha256(data, size, actual);
	return memcmp(actual, expected, sizeof(expected)) ? -EBADMSG : 0;
}

MODULE_FIRMWARE("soc2_2_ram_bt_1d_1_hdr.bin");
MODULE_FIRMWARE("soc2_2_ram_wifi_1d_1_hdr.bin");
MODULE_FIRMWARE("soc2_2_ram_mcu_1d_1_hdr.bin");
MODULE_FIRMWARE("WMT_SOC.cfg");
