#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Pack an isolated RAM diagnostic or the read-only Ubuntu boot probe."""
import argparse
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


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def lk_kernel(out, target):
    # L83 LK reads SCP firmware in parallel with inflate. The small diagnostic
    # Image finishes first and LK aborts during its second SCP read. Keep the
    # gzip output span close to the working 5.10 Image (47,584,724 bytes).
    # Do not patch the arm64 header, executable code, DTB or SCP firmware.
    raw = gzip.decompress((out / "Image.gz").read_bytes())
    padded = raw.ljust(45 << 20, b"\0")
    if len(padded) > 0x7c80000:
        raise SystemExit("Image would overlap LK's FDT at 0x47c80000")
    target.write_bytes(subprocess.check_output(["gzip", "-n", "-9", "-c"], input=padded))


def build(ubuntu):
    out = ROOT / ("build/mainline/ubuntu/images" if ubuntu else "build/mainline/images")
    image = "yunluo-ubuntu-test.img" if ubuntu else "yunluo-mainline-test.img"
    dtb = "mt6789-xiaomi-yunluo-ubuntu.dtb" if ubuntu else "mt6789-xiaomi-yunluo.dtb"
    runtime = ROOT / "runtime"
    checks = (runtime / "SHA256SUMS").read_text().splitlines()
    for name in ("boot-v4.header", "busybox"):
        if f"{digest(runtime / name)}  {name}" not in checks:
            raise SystemExit(f"runtime/{name} failed verification")
    with tempfile.TemporaryDirectory(dir=out.parent) as staging:
        tree = Path(staging) / "root"
        for name in ("dev", "proc", "sys", "yunluo"):
            (tree / name).mkdir(parents=True, mode=0o755)
        files = [(runtime / "busybox", "busybox"),
                 (HERE / ("ubuntu/init" if ubuntu else "initramfs/init"), "init"),
                 (out.parent / "reboot-bootloader", "reboot-bootloader")]
        if ubuntu:
            files.append((HERE / "ubuntu/probe", "probe"))
            files.append((out.parent / "ram-snapshot", "ram-snapshot"))
        for src, name in files:
            dest = tree / "yunluo" / name
            shutil.copyfile(src, dest)
            dest.chmod(0o755)
        (tree / "yunluo/sh").symlink_to("busybox")
        for path in tree.rglob("*"):
            os.utime(path, (0, 0), follow_symlinks=False)
        new = Path(staging) / image
        kernel = Path(staging) / "Image-lk.gz"
        lk_kernel(out, kernel)
        pack(tree, kernel, new, build_identity=b"yunluo@mainline")
        new.replace(out / image)
    (out / "SHA256SUMS").write_text("".join(
        f"{digest(out / name)}  {name}\n" for name in ("Image.gz", dtb, image)))
    print(out / image)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--ubuntu", action="store_true")
    build(parser.parse_args().ubuntu)
