#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Boot the actual v4 payload on virt and inspect the emulated RAM afterwards."""
import gzip
import os
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path

from handoff import BOARD, FIXTURE, OUT, get, put, require, translate

BOOT = OUT / "images/yunluo-mainline-test.img"
INITRD = 0x58000000
QEMU = ["qemu-system-aarch64", "-cpu", "cortex-a76", "-smp", "8", "-m", "512M",
        "-display", "none", "-monitor", "none", "-serial", "stdio", "-no-reboot",
        "-nic", "none", "-kernel", "Image"]
ARGS = "console=ttyAMA0 rdinit=/yunluo/init loglevel=7 panic=2"
MARKER = b"YUNLUO_MAINLINE init kernel=7.4.0-yunluo-mainline cpus=0-7 clock=arch_sys_counter"


def unpack(tmp, boot=BOOT):
    data = boot.read_bytes()
    require(data[:8] == b"ANDROID!" and struct.unpack_from("<I", data, 40)[0] == 4, "not v4")
    klen, rlen = struct.unpack_from("<II", data, 8)
    start = 4096 + (klen + 4095) // 4096 * 4096
    require(len(data) == start + (rlen + 4095) // 4096 * 4096 <= 64 << 20, "invalid image size")
    image = gzip.decompress(data[4096:4096 + klen])
    raw = gzip.decompress((BOARD.parent / "Image.gz").read_bytes())
    require(image == raw.ljust(45 << 20, b"\0"), "LK payload does not match the compiled Image")
    require(raw[56:60] == b"ARMd" and BOARD.read_bytes() in raw, "missing arm64 Image or board DTB")
    require(data[start:start + 4] == bytes.fromhex("02214c18"), "not legacy LZ4")
    require(not any(data[4096 + klen:start]) and not any(data[start + rlen:]), "invalid alignment")
    (tmp / "Image").write_bytes(image)
    return data[start:start + rlen]


def run(tmp, name, extra, required):
    path = OUT / f"qemu-{name}.log"
    with path.open("wb") as log:
        result = subprocess.run(QEMU + extra, cwd=tmp, stdout=log, stderr=subprocess.STDOUT, timeout=90)
    log = path.read_bytes()
    failures = (b"Kernel panic", b"Internal error:", b"unpacking failed", b"failed to reserve memory")
    require(result.returncode == 0 and not any(msg in log for msg in failures) and
            all(msg in log for msg in [MARKER, *required]), f"QEMU {name} failed, see {path}")
    print(f"QEMU {name}: Linux 7.4.0, 8 CPUs and initramfs OK", flush=True)


def add_node(path, node):
    subprocess.run(["fdtput", "-c", path, node], check=True)


def emulate_lk(tmp, ramdisk):
    # virt's default initrd starts at 0x48000000, overlapping Yunluo ramoops.
    # Use the loader with explicit addresses and preserve QEMU's GIC and PSCI.
    template = tmp / "virt.dtb"
    subprocess.run(QEMU + ["-machine", "virt,gic-version=3,dumpdtb=virt.dtb"],
                   cwd=tmp, check=True, timeout=20, stderr=subprocess.PIPE)
    add_node(template, "/reserved-memory")
    for node in ("/chosen", "/reserved-memory"):
        put(template, node, "#address-cells", "2")
        put(template, node, "#size-cells", "2")
        put(template, node, "ranges")
    lk = tmp / "loader.dtb"
    shutil.copyfile(FIXTURE, lk)
    put(lk, "/chosen", "linux,initrd-end", hex(INITRD + len(ramdisk)))
    (tmp / "initrd").write_bytes(ramdisk)
    dtb = tmp / "test.dtb"
    translate(lk, dtb, template)
    put(dtb, "/memory@40000000", "reg", "0", "40000000", "0", "20000000")

    # Give the reboot-mode driver a fake register in a reserved QEMU RAM page.
    reg = "/reserved-memory/test@50000000"
    add_node(dtb, reg)
    put(dtb, reg, "reg", "0", "50000000", "0", "1000")
    put(dtb, reg, "no-map")
    ctrl = "/syscon@50000000"
    add_node(dtb, ctrl)
    put(dtb, ctrl, "reg", "0", "50000000", "0", "1000")
    put(dtb, ctrl, "compatible", "syscon", "simple-mfd", fmt="s")
    add_node(dtb, ctrl + "/reboot-mode")
    mode = "/soc/watchdog@10007000/reboot-mode"
    put(dtb, ctrl + "/reboot-mode", "compatible", get(BOARD, mode, "compatible", "s"), fmt="s")
    for key in ("offset", "mask", "mode-bootloader"):
        put(dtb, ctrl + "/reboot-mode", key, get(BOARD, mode, key))
    with (tmp / "ram").open("w+b") as ram:
        ram.truncate(512 << 20)
        ram.seek(0x10000024)
        ram.write(struct.pack("<I", 0x76543210))
        ram.flush()
        run(tmp, "handoff", ["-machine", "virt,gic-version=3,memory-backend=dram",
            "-object", "memory-backend-file,id=dram,size=512M,share=on,mem-path=ram",
            "-device", f"loader,file=initrd,addr={INITRD:#x},force-raw=on",
            "-dtb", "test.dtb", "-append", ARGS],
            [b"YUNLUO_MAINLINE fb0=1200,2000", b"RAM test complete",
             b"Restarting system with command 'bootloader'"])
        ram.seek(0x0811f000)
        console = ram.read(0x40000)
        require(console.startswith(b"DBGC") and MARKER in console, "missing 5.10-compatible console")
        ram.seek(0x10000024)
        require(struct.unpack("<I", ram.read(4))[0] == 0x76543213, "wrong reboot mode or mask")
    print("QEMU handoff: framebuffer, ramoops and masked reboot-mode write OK")


def main():
    with tempfile.TemporaryDirectory(dir=OUT) as folder:
        tmp = Path(folder)
        ramdisk = unpack(tmp)
        (tmp / "initrd").write_bytes(ramdisk)
        run(tmp, "virt", ["-machine", "virt,gic-version=3", "-initrd", "initrd",
                          "-append", ARGS + " yunluo.test=qemu"],
            [b"YUNLUO_MAINLINE qemu complete", b"reboot: Power down"])
        if vendor := os.environ.get("VENDOR_RAMDISK"):
            ramdisk = Path(vendor).read_bytes() + ramdisk
            require(len(ramdisk) < 0x8000000, "combined ramdisk is too large")
            print("Including local vendor ramdisk in the handoff test")
        emulate_lk(tmp, ramdisk)


if __name__ == "__main__":
    main()
