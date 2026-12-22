// SPDX-License-Identifier: GPL-3.0-only
/*
 * Create exactly one transient device-mapper snapshot. Its origin must
 * already be read-only. Only the sparse in-memory brd device is writable.
 * No merge, snapshot-origin, interactive table or persistent metadata.
 */
#include <nolibc.h>
#include <sys/sysmacros.h>
#include <linux/dm-ioctl.h>
#include <linux/fs.h>

static struct {
	struct dm_ioctl header;
	struct dm_target_spec target;
	char params[128];
} table;

static void prepare(void)
{
	memset(&table, 0, sizeof(table));
	table.header.version[0] = DM_VERSION_MAJOR;
	table.header.version[1] = DM_VERSION_MINOR;
	table.header.version[2] = DM_VERSION_PATCHLEVEL;
	table.header.data_size = sizeof(table);
	table.header.data_start = sizeof(struct dm_ioctl);
	strcpy(table.header.name, "yunluo-ram");
}

int main(int argc, char **argv)
{
	struct stat origin, cow;
	unsigned long sectors;
	int base, ram, ctl, ro, len;

	if (argc != 2)
		return 1;
	base = open(argv[1], O_RDONLY | O_NOFOLLOW);
	ram = open("/dev/ram0", O_RDONLY | O_NOFOLLOW);
	if (base < 0 || ram < 0 || fstat(base, &origin) || fstat(ram, &cow) ||
	    !S_ISBLK(origin.st_mode) || !S_ISBLK(cow.st_mode) ||
	    major(cow.st_rdev) != 1 || minor(cow.st_rdev) != 0 ||
	    origin.st_rdev == cow.st_rdev || ioctl(base, BLKROGET, &ro) || !ro ||
	    ioctl(base, BLKGETSIZE, &sectors) || !sectors)
		return 2;

	ctl = open("/dev/mapper/control", O_RDWR | O_CLOEXEC);
	prepare();
	if (ctl < 0 || ioctl(ctl, DM_DEV_CREATE, &table))
		return 3;

	prepare();
	table.header.target_count = 1;
	table.target.length = sectors;
	table.target.next = sizeof(table.target) + sizeof(table.params);
	strcpy(table.target.target_type, "snapshot");
	/* N = transient store, 8 sectors per chunk = one 4 KiB page. */
	len = snprintf(table.params, sizeof(table.params), "%u:%u 1:0 N 8",
		       (unsigned int)major(origin.st_rdev), (unsigned int)minor(origin.st_rdev));
	if (len <= 0 || len >= (int)sizeof(table.params) ||
	    ioctl(ctl, DM_TABLE_LOAD, &table))
		return 4;
	prepare();
	if (ioctl(ctl, DM_DEV_SUSPEND, &table))
		return 5;
	return 0;
}
