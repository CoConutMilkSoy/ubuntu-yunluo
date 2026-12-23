#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Boot the packaged payload against the project's ARM64 Ubuntu desktop."""
import os
import shutil
import subprocess
import tempfile
import time
from pathlib import Path

from PIL import Image

from boot import INITRD, add_node, unpack
from handoff import BOARD, FIXTURE, HERE, OUT, get, listing, put, require, translate

QEMU = ["qemu-system-aarch64", "-cpu", "cortex-a76", "-smp", "4", "-m", "2048M",
        "-display", "none", "-monitor", "none", "-serial", "stdio", "-no-reboot",
        "-nic", "none", "-kernel", "Image"]
BOOT = BOARD.parent / ("yunluo-ubuntu-dev.img" if os.environ.get("YUNLUO_DEVELOPMENT") == "1"
                       else "yunluo-ubuntu-test.img")
BASE = HERE.parents[1] / "runtime/base/SHA256SUMS"
DISK = OUT / ("ubuntu-" + BASE.read_text().split()[0] + ".raw")


def prepare(tmp, boot=BOOT):
    ramdisk = unpack(tmp, boot)
    if vendor := os.environ.get("VENDOR_RAMDISK"):
        ramdisk = Path(vendor).read_bytes() + ramdisk
    require(len(ramdisk) < 0x8000000, "combined ramdisk exceeds test reservation")
    (tmp / "initrd").write_bytes(ramdisk)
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
    dtb = tmp / "test.dtb"
    translate(lk, dtb, template)
    put(dtb, "/memory@40000000", "reg", "0", "40000000", "0", "80000000")
    require(get(BOARD, "/soc/ufs@11270000", "compatible", "s") ==
            "mediatek,mt6789-ufshci mediatek,mt8183-ufshci", "UFS host missing")
    require("mediatek,ufs-disable-mcq" in listing(BOARD, "/soc/ufs@11270000", "-p"),
            "legacy UFS doorbell workaround missing")
    expected_role = "otg" if os.environ.get("YUNLUO_INSTALLED") == "1" else "peripheral"
    require(get(BOARD, "/soc/usb@11200000", "dr_mode", "s") == expected_role,
            "unexpected USB role")
    args = get(BOARD, "/chosen", "bootargs", "s").replace("console=tty0", "console=ttyAMA0")
    return (args.replace("loglevel=6", "loglevel=7") +
            " yunluo.test=qemu systemd.journald.forward_to_kmsg=yes")


def screenshot(tmp):
    with (tmp / "ram").open("rb") as memory:
        memory.seek(0x12000000)
        frame = Image.frombytes("RGB", (1200, 2000), memory.read(4864 * 2000),
                                "raw", "BGRX", 4864, 1)
    frame.save(OUT / "qemu-ubuntu.png")
    return frame


def run(tmp, args, disk, fmt, name, required, timeout):
    path = OUT / f"qemu-{name}.log"
    frame = None
    with path.open("wb") as log, subprocess.Popen(QEMU + [
            "-machine", "virt,gic-version=3,memory-backend=dram",
            "-object", "memory-backend-file,id=dram,size=2048M,share=on,mem-path=ram",
            "-device", f"loader,file=initrd,addr={INITRD:#x},force-raw=on",
            "-dtb", "test.dtb", "-append", args,
            "-drive", f"if=none,id=ubuntu,format={fmt},file={disk},readonly=on",
            "-device", "virtio-blk-device,drive=ubuntu"],
            cwd=tmp, stdout=log, stderr=subprocess.STDOUT) as result:
        try:
            deadline = time.monotonic() + timeout
            while result.poll() is None:
                require(time.monotonic() < deadline, f"QEMU {name} timed out, see {path}")
                if name == "ubuntu" and frame is None and b"ubuntu greeter=stable" in path.read_bytes():
                    frame = screenshot(tmp)
                try:
                    result.wait(timeout=0.5)
                except subprocess.TimeoutExpired:
                    pass
        finally:
            if result.poll() is None:
                result.kill()
    log = path.read_bytes()
    failures = [b"Kernel panic", b"Internal error:", b"unpacking failed", b"failed to reserve memory"]
    if name == "ubuntu":
        require(frame is not None and frame.getcolors(128) is None,
                f"No rendered greeter frame, see {path}")
        failures.append(b"YUNLUO_MAINLINE ubuntu failed=")
    else:
        failures.append(b"YUNLUO_MAINLINE ubuntu switching=")
    require(result.returncode == 0 and not any(msg in log for msg in failures) and
            all(msg in log for msg in [*required, b"reboot: Power down"]),
            f"QEMU {name} failed, see {path}")
    print(f"QEMU {name}: OK", flush=True)


def main():
    with tempfile.TemporaryDirectory(dir=OUT) as folder:
        tmp = Path(folder)
        args = prepare(tmp)
        # Corrupt only the test overlay's ext4 s_state. A failed safety
        # check must stop in initramfs, even with a valid Ubuntu installation.
        bad = tmp / "dirty.qcow2"
        subprocess.run(["qemu-img", "create", "-q", "-f", "qcow2", "-F", "raw",
                        "-b", DISK, bad], check=True)
        subprocess.run(["qemu-io", "-f", "qcow2", "-c",
                        f"write -q -P 0 {(1 << 20) + 1082} 2", bad], check=True)
        run(tmp, args, bad, "qcow2", "unclean",
            [b"YUNLUO_MAINLINE ubuntu failed=unclean"], 60)
        (tmp / "ram").unlink()
        run(tmp, args + " yunluo.mount-only", DISK, "raw", "clean",
            [b"YUNLUO_MAINLINE ubuntu journal=clean",
             b"YUNLUO_MAINLINE ubuntu mount=verified"], 60)
        (tmp / "ram").unlink()
        # Replace the entire primary superblock in the test overlay with
        # the matching checksummed needs_recovery fixture. Boot read-only.
        shutil.copyfile(str(DISK) + ".recovery", tmp / "recovery.sb")
        subprocess.run(["qemu-io", "-f", "qcow2", "-c",
                        f"write -q -s recovery.sb {(1 << 20) + 1024} 1024", bad],
                       cwd=tmp, check=True)
        run(tmp, args, bad, "qcow2", "ubuntu", [
            b"YUNLUO_MAINLINE ubuntu build=" + (BOARD.parent / "build-id").read_bytes().strip(),
            b"YUNLUO_MAINLINE ubuntu disk=userdata sectors=10485760 ro=1",
            b"YUNLUO_MAINLINE ubuntu journal=ram-snapshot origin_ro=1 origin_recovery=1 snapshot_recovery=0",
            b"YUNLUO_MAINLINE ubuntu lower=ext4 ro=1 noload=1 upper=tmpfs root=overlay",
            b"YUNLUO_MAINLINE ubuntu pid1=systemd root=overlay",
            b"YUNLUO_MAINLINE ubuntu multi=1 graphical=1 gdm=1 drm=1 greeter=1 shell=1 wayland=1",
            b"YUNLUO_MAINLINE ubuntu greeter=stable",
            b"YUNLUO_MAINLINE ubuntu return=complete"], 400)


if __name__ == "__main__":
    main()
