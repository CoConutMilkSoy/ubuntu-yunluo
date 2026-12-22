// SPDX-License-Identifier: GPL-2.0-only
/* Run the exact same early-boot translation against a host-side FDT. */
#include <stdlib.h>
#include "../yunluo-fdt.c"

static unsigned char src[2 << 20] __attribute__((aligned(8)));
static unsigned char board[65536] __attribute__((aligned(8)));
static unsigned char result[65536] __attribute__((aligned(8)));

static void read_tree(const char *file, void *buf, size_t max)
{
	FILE *fp = fopen(file, "rb");
	size_t len;

	if (!fp) {
		perror(file);
		exit(2);
	}
	len = fread(buf, 1, max, fp);
	if (ferror(fp) || fgetc(fp) != EOF || fclose(fp) ||
	    fdt_check_full(buf, len)) {
		fprintf(stderr, "invalid DTB: %s\n", file);
		exit(2);
	}
}

int main(int argc, char **argv)
{
	int len;

	if (argc != 3)
		return 2;
	read_tree(argv[1], src, sizeof(src));
	read_tree(argv[2], board, sizeof(board));
	len = translate(src, board, result, sizeof(result));
	if (len < 0) {
		fprintf(stderr, "handoff: %s\n", fdt_strerror(len));
		return 1;
	}
	if (!len)
		return 0;
	if (fdt_check_full(result, len) ||
	    fwrite(result, 1, len, stdout) != (size_t)len)
		return 2;
	return 0;
}
