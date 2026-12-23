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
UBUNTU_EVENTS = re.compile(
    rb"YUNLUO_MAINLINE ubuntu (?:"
    rb"start=(?:board|qemu)|disk=userdata sectors=[0-9]+ ro=1|"
    rb"watchdog=mtk timeout=[0-9]+|"
    rb"build=[a-f0-9]{16}|"
    rb"touch=(?:loading|ready|unavailable)|"
    rb"development=(?:testing|waiting|ready)|"
    rb"usb=(?:loading|loaded|controller|bound|network|sshd|failed-(?:module|udc|configfs|ecm|bind|network|sshd))|"
    rb"journal=(?:clean|ram-snapshot origin_ro=1 origin_recovery=1 snapshot_recovery=0)|"
    rb"lower=ext4 ro=1 noload=1 upper=tmpfs root=overlay|switching=systemd|"
    rb"timer=[0-9]+|pid1=systemd root=overlay|"
    rb"multi=[01] graphical=[01] gdm=[01] drm=[01] greeter=[01] shell=[01] wayland=[01]|"
    rb"greeter=stable|return=(?:complete|timeout|root)|"
    rb"failed=(?:platform|watchdog|ambiguous|bus|size|host|scsi|userdata|readonly|ext4|unclean|"
    rb"snapshot|replay|recovery|mkdir|mount|identity|tmpfs|overlay|copyup|detach|setup|mask|move|timer))\b"
)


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


def inspect(data, ubuntu=False, build_id=None):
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
        if b"yunluo-mainline" not in buf and b"YUNLUO_MAINLINE ubuntu " not in buf:
            continue
        if build_id and not re.search(rb"YUNLUO_MAINLINE ubuntu build=" +
                                      re.escape(build_id.encode()) + rb"\b", buf):
            continue
        for pattern in (
            rb"Linux version [0-9.]+-yunluo-mainline",
            rb"yunluo: registered printk ring with MT6789 log_store",
            rb"yunluo: imported LK memory and initrd into the MT6789 board tree",
            rb"yunluo: armed Fastboot return for this test",
            rb"yunluo: cannot arm test return \(-[0-9]+\)",
            rb"psci: PSCIv[0-9.]+ detected in firmware",
            rb"arch_timer: cp15 timer running at [0-9.]+MHz",
            rb"SMP: Total of [0-9]+ processors activated",
            rb"YUNLUO_MAINLINE init kernel=[0-9.]+-yunluo-mainline cpus=[0-9,-]+ clock=[a-z0-9_-]+",
            rb"YUNLUO_MAINLINE memory_kib=[0-9]+",
            rb"YUNLUO_MAINLINE fb0=[0-9]+,[0-9]+",
            rb"YUNLUO_MAINLINE syscon reboot modes=bootloader",
            rb"YUNLUO_MAINLINE RAM test complete",
            rb"Initialized simpledrm [0-9.]+ for [0-9a-f]+\.framebuffer on minor [0-9]+",
            rb"mtk-wdt 10007000.watchdog: Watchdog enabled \(timeout=[0-9]+ sec, nowayout=[01]\)",
            rb"scsi host[0-9]+: ufshcd(?:-mtk|-platform)?",
            rb"ufshcd_add_scsi_host: failed to initialize \(legacy doorbell mode not supported\)",
            rb"EXT4-fs \(sd[a-z][0-9]+\): mounted filesystem",
            rb"reboot: Restarting system with command 'bootloader'",
            rb"Kernel panic - not syncing",
        ):
            match = re.search(pattern, buf)
            if match:
                print(match[0].decode())
        for marker in UBUNTU_EVENTS.finditer(buf):
            print(marker[0].decode())
        if ubuntu:
            required = (b"ubuntu start=board", b"ubuntu disk=userdata sectors=226951104 ro=1",
                        b"ubuntu lower=ext4 ro=1 noload=1 upper=tmpfs root=overlay",
                        b"ubuntu pid1=systemd root=overlay",
                        b"ubuntu multi=1 graphical=1 gdm=1 drm=1 greeter=1 shell=1 wayland=1",
                        b"ubuntu greeter=stable", b"ubuntu return=complete")
        else:
            required = (b"YUNLUO_MAINLINE init kernel=", b"YUNLUO_MAINLINE RAM test complete")
        found = (all(item in buf for item in required) and b"Kernel panic - not syncing" not in buf
                 and b"YUNLUO_MAINLINE ubuntu failed=" not in buf)
    return found


def main():
    parser = argparse.ArgumentParser(description="Read Yunluo LK and mainline boot markers")
    parser.add_argument("--ubuntu", action="store_true", help="require the Ubuntu Wayland greeter")
    parser.add_argument("--build-id", help="require the build-id from the Ubuntu image directory")
    parser.add_argument("path", type=Path, nargs="?", default=Path("/dev/disk/by-partlabel/expdb"))
    args = parser.parse_args()
    if args.build_id and (not args.ubuntu or not re.fullmatch("[a-f0-9]{16}", args.build_id)):
        parser.error("--build-id requires --ubuntu and exactly 16 lowercase hex digits")
    with args.path.open("rb") as source:
        source.seek(-LOG_SIZE, 2)
        data = source.read(LOG_SIZE)
    if not inspect(data, args.ubuntu, args.build_id):
        mode = "Ubuntu" if args.ubuntu else "RAM"
        raise SystemExit(f"No completed mainline {mode} test in the retained kernel records")


if __name__ == "__main__":
    main()
