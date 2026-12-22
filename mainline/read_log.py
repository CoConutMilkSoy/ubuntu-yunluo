#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Read the last 2 MiB of the MT6789 log store. Never print raw firmware
# records, the boot arguments, serial numbers or other device identifiers.
import argparse
import re
import struct
from pathlib import Path

LOG_SIZE = 2 << 20
HEADER = LOG_SIZE - 4096
SLOTS = 16
PL_LK = 1
KERNEL = 3


def records(data):
    if len(data) != LOG_SIZE:
        raise ValueError("short log store")
    magic, pos, _, index = struct.unpack_from("<4I", data, HEADER)
    if magic != 0x785690ef or index >= SLOTS or pos > HEADER:
        raise ValueError("unknown log store header")
    for i in range(SLOTS):
        slot = (index + i) % SLOTS
        kind, start, end = struct.unpack_from("<3I", data, HEADER + 52 + 12 * slot)
        if kind not in (PL_LK, KERNEL) or start >= HEADER or end > HEADER or start == end:
            continue
        buf = data[start:end] if end > start else data[start:HEADER] + data[:end]
        yield kind, buf


def inspect(data):
    found = False
    # Only the latest identifiable mainline attempt can satisfy the check.
    for kind, buf in records(data):
        if kind == PL_LK:
            size = re.search(rb"kernel_sz=(0x[0-9a-fA-F]{8})", buf)
            duration = re.search(rb"decompress_kernel takes ([0-9]+) ms", buf)
            if size and duration:
                stage = "jump to Linux" if b"jump to linux kernel 64Bit" in buf else "no Linux jump"
                print(f"LK gzip={size[1].decode()} inflate={duration[1].decode()} ms, {stage}")
            mode = re.search(rb"NONRST_REG2:\s+0x([0-9a-fA-F]+)", buf)
            if mode:
                print(f"Preloader reboot mode={int(mode[1], 16) & 15}")
            continue
        if b"yunluo-mainline" not in buf:
            continue
        for pattern in (
            rb"Linux version [0-9.]+-yunluo-mainline",
            rb"yunluo: registered printk ring with MT6789 log_store",
            rb"yunluo: imported LK memory and initrd into the MT6789 board tree",
            rb"psci: PSCIv[0-9.]+ detected in firmware",
            rb"arch_timer: cp15 timer running at [0-9.]+MHz",
            rb"SMP: Total of [0-9]+ processors activated",
            rb"YUNLUO_MAINLINE init kernel=[0-9.]+-yunluo-mainline cpus=[0-9,-]+ clock=[a-z0-9_-]+",
            rb"YUNLUO_MAINLINE memory_kib=[0-9]+",
            rb"YUNLUO_MAINLINE fb0=[0-9]+,[0-9]+",
            rb"YUNLUO_MAINLINE syscon reboot modes=bootloader",
            rb"YUNLUO_MAINLINE RAM test complete",
            rb"reboot: Restarting system with command 'bootloader'",
            rb"Kernel panic - not syncing",
        ):
            match = re.search(pattern, buf)
            if match:
                print(match[0].decode())
        found = (b"YUNLUO_MAINLINE init kernel=" in buf and
                 b"YUNLUO_MAINLINE RAM test complete" in buf and
                 b"Kernel panic - not syncing" not in buf)
    return found


def main():
    parser = argparse.ArgumentParser(description="Read Yunluo LK and mainline boot markers")
    parser.add_argument("path", type=Path, nargs="?", default=Path("/dev/disk/by-partlabel/expdb"))
    args = parser.parse_args()
    with args.path.open("rb") as source:
        source.seek(-LOG_SIZE, 2)
        data = source.read(LOG_SIZE)
    if not inspect(data):
        raise SystemExit("No completed mainline RAM test in the retained kernel records")


if __name__ == "__main__":
    main()
