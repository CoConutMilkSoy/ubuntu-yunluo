// SPDX-License-Identifier: GPL-2.0-or-later
/* Exercise the exact firmware and input parsers used in the SPI driver. */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

static inline u32 get_unaligned_le32(const u8 *p)
{
	return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

#include "../ubuntu/novatek-nt36523.h"

static void test_fw(const char *path, u8 version)
{
	struct nt36523_section s[4];
	static u8 image[NT36523_FW_SIZE];
	FILE *file = fopen(path, "rb");

	assert(file && fread(image, 1, sizeof(image), file) == sizeof(image));
	assert(fgetc(file) == EOF && !ferror(file));
	fclose(file);
	assert(!nt36523_sections(image, sizeof(image), s));
	assert(image[sizeof(image) - 4096] == version);
	assert(s[0].offset == 0x200 && s[0].address == 0 && s[0].crc);
	assert(s[1].offset == 0x22000 && s[1].address == 0x20000 && s[1].crc);
	assert(s[2].address == 0x2b658 && s[3].address == 0x2b758);
	assert(nt36523_sections(image, 0, s) == -EINVAL);
	assert(nt36523_sections(image, sizeof(image) - 1, s) == -EINVAL);

	const unsigned int offsets[] = { 0, 7, 11, 15, 19, 23, 0x28, 0x34, 0xff - 4,
					  0x1f0 + 3, 0x1f0 + 4, sizeof(image) - 4095,
					  sizeof(image) - 1 };
	for (unsigned int i = 0; i < sizeof(offsets) / sizeof(offsets[0]); i++) {
		image[offsets[i]] ^= 0xff;
		assert(nt36523_sections(image, sizeof(image), s) == -EINVAL);
		image[offsets[i]] ^= 0xff;
	}
	printf("NT36523 firmware %u: 4 SRAM sections, invalid images rejected\n", version);
}

static void test_frame(void)
{
	struct nt36523_contact c;
	u8 data[NT36523_FRAME_LEN] = { 0 };

	for (unsigned int i = 0; i < NT36523_CONTACTS; i++) {
		assert(!nt36523_contact(data, i, &c));
		u8 *p = data + i * 6;
		u16 x = i * 1199 / 9, y = i * 1999 / 9;

		p[0] = ((i + 1) << 3) | (1 + (i & 1));
		p[1] = x >> 4;
		p[2] = y >> 4;
		p[3] = (x << 4) | (y & 15);
		p[4] = i;
		p[5] = i + 1;
	}
	data[62] = 1;
	data[63] = 4;
	for (int i = 0; i < NT36523_FRAME_LEN - 1; i++)
		data[64] -= data[i];
	assert(nt36523_valid_frame(data));
	for (unsigned int i = 0; i < NT36523_CONTACTS; i++) {
		assert(nt36523_contact(data, i, &c));
		assert(c.slot == i && c.x == i * 1199 / 9 && c.y == i * 1999 / 9);
		assert(c.major == (i ? i : 1));
		assert(c.pressure == (i == 0 ? 257 : i == 1 ? 1000 : i + 1));
	}
	data[0] = (1 << 3) | 3;
	assert(!nt36523_valid_frame(data) && !nt36523_contact(data, 0, &c));
	data[0] = (11 << 3) | 1;
	assert(!nt36523_contact(data, 0, &c));
	puts("NT36523 ten contacts, corners, release, pressure and checksum: OK");
}

int main(int argc, char **argv)
{
	assert(argc == 3);
	test_fw(argv[1], 13);
	test_fw(argv[2], 12);
	test_frame();
	return 0;
}
