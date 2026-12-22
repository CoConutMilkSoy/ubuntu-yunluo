#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Build the RAM-only diagnostic boot image, never a persistent rootfs."""
import gzip
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path.insert(0, str(ROOT / "scripts/image"))
from boot import pack

OUT = ROOT / "build/mainline/images"
IMAGE = "yunluo-mainline-test.img"
DTB = "mt6789-xiaomi-yunluo.dtb"


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def lk_kernel(target):
    # L83 LK reads SCP firmware in parallel with inflate. The small diagnostic
    # Image finishes first and LK aborts during its second SCP read. Keep the
    # gzip output span close to the working 5.10 Image (47,584,724 bytes).
    # Do not patch the arm64 header, executable code, DTB or SCP firmware.
    raw = gzip.decompress((OUT / "Image.gz").read_bytes())
    padded = raw.ljust(45 << 20, b"\0")
    if len(padded) > 0x7c80000:
        raise SystemExit("Image would overlap LK's FDT at 0x47c80000")
    target.write_bytes(subprocess.check_output(["gzip", "-n", "-9", "-c"], input=padded))


def build():
    runtime = ROOT / "runtime"
    checks = (runtime / "SHA256SUMS").read_text().splitlines()
    for name in ("boot-v4.header", "busybox"):
        if f"{digest(runtime / name)}  {name}" not in checks:
            raise SystemExit(f"runtime/{name} failed verification")
    with tempfile.TemporaryDirectory(dir=OUT.parent) as staging:
        tree = Path(staging) / "root"
        for name in ("dev", "proc", "sys", "yunluo"):
            (tree / name).mkdir(parents=True, mode=0o755)
        for src, name in ((runtime / "busybox", "busybox"),
                          (HERE / "initramfs/init", "init"),
                          (OUT.parent / "reboot-bootloader", "reboot-bootloader")):
            dest = tree / "yunluo" / name
            shutil.copyfile(src, dest)
            dest.chmod(0o755)
        (tree / "yunluo/sh").symlink_to("busybox")
        for path in tree.rglob("*"):
            os.utime(path, (0, 0), follow_symlinks=False)
        new = Path(staging) / IMAGE
        kernel = Path(staging) / "Image-lk.gz"
        lk_kernel(kernel)
        pack(tree, kernel, new, build_identity=b"yunluo@mainline")
        new.replace(OUT / IMAGE)
    (OUT / "SHA256SUMS").write_text("".join(
        f"{digest(OUT / name)}  {name}\n" for name in ("Image.gz", DTB, IMAGE)))
    print(OUT / IMAGE)


if __name__ == "__main__":
    build()
