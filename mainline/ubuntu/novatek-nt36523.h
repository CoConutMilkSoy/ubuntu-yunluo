/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * NT36523 cascade firmware and event formats, based on nt36xxx_fw_update.c
 * and nt36xxx.c from the Redmi Pad Android kernel.
 * Copyright (C) 2010 - 2018 Novatek, Inc.
 * Copyright (C) 2022 XiaoMi, Inc.
 */
#ifndef _NOVATEK_NT36523_H
#define _NOVATEK_NT36523_H

#define NT36523_FW_SIZE		0x30000
#define NT36523_INFO_SIZE	0x100
#define NT36523_EVENT		0x2fe00
#define NT36523_CONTACTS	10
#define NT36523_FRAME_LEN	65
#define NT36523_MAX_PRESSURE	1000

struct nt36523_section {
	u32 offset;
	u32 address;
	u32 length;
	u32 crc;
};

struct nt36523_contact {
	u16 x;
	u16 y;
	u16 pressure;
	u8 slot;
	u8 major;
};

/*
 * L83 has two cascaded dies. ILM and DLM are followed by a copy of each
 * 256-byte header. Sizes in the file and CRC engines are inclusive.
 * Validate all four transfers before writing to the controller.
 */
static inline int nt36523_sections(const u8 *data, size_t size,
				  struct nt36523_section sec[4])
{
	const u8 *p;
	unsigned int i;

	if (size != NT36523_FW_SIZE ||
	    memcmp(data + size - 3, "NVT", 3) ||
	    data[size - 4096] + data[size - 4095] != 255 ||
	    get_unaligned_le32(data) != NT36523_INFO_SIZE * 2 ||
	    !(data[0x20] & 0x02) || (data[0x28] & 0x10))
		return -EINVAL;

	for (i = 0; i < 2; i++) {
		p = data + i * 12;
		sec[i].offset = get_unaligned_le32(p);
		sec[i].address = get_unaligned_le32(p + 4);
		sec[i].length = get_unaligned_le32(p + 8);
		sec[i].crc = get_unaligned_le32(data + 0x18 + i * 4);
	}
	/* This driver supports the two stock L83 images without overlays. */
	for (i = 0x30; i < NT36523_INFO_SIZE - 16; i += 16)
		if (get_unaligned_le32(data + i + 4))
			return -EINVAL;
	for (i = 0; i < 2; i++) {
		p = data + (i + 1) * NT36523_INFO_SIZE - 16;
		sec[i + 2].address = get_unaligned_le32(p);
		sec[i + 2].length = get_unaligned_le32(p + 4);
		sec[i + 2].offset = get_unaligned_le32(p + 8);
		sec[i + 2].crc = get_unaligned_le32(p + 12);
		if (sec[i + 2].length != NT36523_INFO_SIZE - 1 ||
		    sec[i + 2].offset != NT36523_INFO_SIZE * i)
			return -EINVAL;
	}

	for (i = 0; i < 4; i++) {
		if (!sec[i].length || sec[i].length > 0x1ffff ||
		    sec[i].offset >= size || sec[i].length >= size - sec[i].offset ||
		    sec[i].address >= NT36523_EVENT ||
		    sec[i].length >= NT36523_EVENT - sec[i].address)
			return -EINVAL;
	}
	return 0;
}

static inline bool nt36523_valid_frame(const u8 *data)
{
	unsigned int i;
	u8 checksum = 0;

	for (i = 0; i < NT36523_FRAME_LEN; i++)
		checksum += data[i];
	return checksum == 0;
}

static inline bool nt36523_contact(const u8 *data, unsigned int index,
				   struct nt36523_contact *c)
{
	const u8 *p = data + index * 6;
	u8 id = p[0] >> 3;
	u8 state = p[0] & 7;

	if (!id || id > NT36523_CONTACTS || (state != 1 && state != 2))
		return false;

	c->slot = id - 1;
	c->x = (p[1] << 4) | (p[3] >> 4);
	c->y = (p[2] << 4) | (p[3] & 0x0f);
	c->major = p[4] ? p[4] : 1;
	c->pressure = p[5];
	if (index < 2)
		c->pressure |= (u16)data[62 + index] << 8;
	if (!c->pressure)
		c->pressure = 1;
	if (c->pressure > NT36523_MAX_PRESSURE)
		c->pressure = NT36523_MAX_PRESSURE;
	return true;
}
#endif
