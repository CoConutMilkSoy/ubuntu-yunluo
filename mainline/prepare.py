#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Fetch pinned upstream inputs. Only modify project-managed source trees."""
import hashlib
import shutil
import subprocess
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
CACHE = ROOT / "downloads/mainline"
KERNEL = ROOT / "kernel/linux-7.4"
GCC = ROOT / "toolchains/gcc-15.3.0-nolibc"
HOOKS = (
    "arch/arm64/Kconfig.platforms",
    "arch/arm64/kernel/Makefile",
    "arch/arm64/kernel/setup.c",
    "arch/arm64/boot/dts/mediatek/Makefile",
)


def fetch(url, sha):
    CACHE.mkdir(parents=True, exist_ok=True)
    archive = CACHE / url.rsplit("/", 1)[1]
    path = archive if archive.exists() else archive.with_suffix(".part")
    if path != archive:
        subprocess.run(["curl", "-fL", "--retry", "3", "--proto", "=https",
                        "--proto-redir", "=https", "-o", path, url], check=True)
    with path.open("rb") as src:
        actual = hashlib.file_digest(src, "sha256").hexdigest()
    if actual != sha:
        raise SystemExit(f"SHA256 mismatch for {path}, expected {sha}, got {actual}")
    if path != archive:
        path.replace(archive)
    return archive


def extract(target, url, sha):
    marker = ".yunluo-source"
    if target.exists():
        stamp = target / marker
        if not stamp.is_file() or stamp.read_text().strip() != sha:
            raise SystemExit(f"Refusing to overwrite unmanaged directory {target}")
        return
    archive = fetch("https://cdn.kernel.org/pub/" + url, sha)
    target.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=target.parent) as staging:
        subprocess.run(["tar", "-xJf", archive, "-C", staging], check=True)
        tree = Path(staging) / target.name
        if target == KERNEL:
            for name in HOOKS:
                saved = tree / ".yunluo-original" / name
                saved.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(tree / name, saved)
        (tree / marker).write_text(sha + "\n")
        tree.rename(target)


def update(src, dest):
    if not dest.exists() or src.read_bytes() != dest.read_bytes():
        shutil.copyfile(src, dest)


def prepare():
    extract(KERNEL, "linux/kernel/v7.x/linux-7.4.tar.xz",
            "59e4a4492710120c2bbbb4308a230137d40e5c3addfda656ef443153f02c5db6")
    extract(GCC, "tools/crosstool/files/bin/x86_64/15.3.0/"
            "x86_64-gcc-15.3.0-nolibc-aarch64-linux.tar.xz",
            "56ee41da01c4aae80885565d440a65b8b75aa8502f198b5be6499d9ac060e0fc")
    # Always apply to pristine files. Never stack patches on incremental builds.
    with tempfile.TemporaryDirectory(dir=KERNEL.parent) as staging:
        shutil.copytree(KERNEL / ".yunluo-original", staging, dirs_exist_ok=True)
        subprocess.run(["patch", "-s", "--batch", "--fuzz=0", "-p1", "-d", staging,
                        "-i", HERE / "arm64-lk.patch"], check=True)
        for name in HOOKS:
            update(Path(staging) / name, KERNEL / name)
    for name in ("yunluo-fdt.c", "yunluo-fdt.h", "yunluo.dts"):
        update(HERE / name, KERNEL / "arch/arm64/kernel" / name)
    for path in (HERE / "dts").glob("*.dts*"):
        update(path, KERNEL / "arch/arm64/boot/dts/mediatek" / path.name)


if __name__ == "__main__":
    prepare()
