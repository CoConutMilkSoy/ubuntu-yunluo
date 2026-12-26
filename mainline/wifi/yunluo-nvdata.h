/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef YUNLUO_NVDATA_H
#define YUNLUO_NVDATA_H

#include <linux/etherdevice.h>
#include <linux/firmware.h>

#define YUNLUO_WIFI_FILE "yunluo/WIFI"
#define YUNLUO_BT_FILE   "yunluo/BT_Addr"

/*
 * MTK libnvram stores a 0xaa marker and a check byte after each record.
 * The length supplied to the controller excludes both trailer bytes.
 */
static inline int yunluo_read_nvdata(struct device *dev, const char *name,
				    u8 *data, size_t len, size_t addr_offset)
{
	const struct firmware *fw;
	u8 check = 0;
	size_t i;
	int err;

	if (len < ETH_ALEN || (len & 1) || addr_offset > len - ETH_ALEN)
		return -EINVAL;
	err = request_firmware_direct(&fw, name, dev);
	if (err)
		return dev_err_probe(dev, err, "Cannot load %s\n", name);

	err = -EBADMSG;
	if (fw->size != len + 2 || fw->data[len] != 0xaa)
		goto out;
	for (i = 0; i < len; i += 2) {
		check += fw->data[i];
		check ^= fw->data[i + 1];
	}
	if (check != fw->data[len + 1])
		goto out;
	if (!is_valid_ether_addr(fw->data + addr_offset)) {
		err = -EADDRNOTAVAIL;
		goto out;
	}

	memcpy(data, fw->data, len);
	err = 0;
out:
	release_firmware(fw);
	if (err)
		dev_err(dev, "Invalid factory record %s (%d)\n", name, err);
	return err;
}

#endif
