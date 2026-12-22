#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Fetch pinned upstream inputs. Only modify project-managed source trees."""
import argparse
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
UBUNTU = HERE / "ubuntu"
# A checkout made by the first RAM-only builder has no backups of these
# two hooks. Only adopt them if they still match the pinned upstream source.
CLOCK_HOOKS = {
    "drivers/clk/mediatek/Kconfig": "712eede24414e708c2b140e6860111b7f4f8f9f2ef356a2330286c3af1a2d351",
    "drivers/clk/mediatek/Makefile": "6af23f8e56cbb5e9fdda850fb8201f384053f89e8b3347aa8a6cd98239678b11",
}
HOOKS = (
    "arch/arm64/Kconfig.platforms",
    "arch/arm64/kernel/Makefile",
    "arch/arm64/kernel/setup.c",
    "arch/arm64/boot/dts/mediatek/Makefile",
    *CLOCK_HOOKS,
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


def prepare(ubuntu):
    extract(KERNEL, "linux/kernel/v7.x/linux-7.4.tar.xz",
            "59e4a4492710120c2bbbb4308a230137d40e5c3addfda656ef443153f02c5db6")
    extract(GCC, "tools/crosstool/files/bin/x86_64/15.3.0/"
            "x86_64-gcc-15.3.0-nolibc-aarch64-linux.tar.xz",
            "56ee41da01c4aae80885565d440a65b8b75aa8502f198b5be6499d9ac060e0fc")
    for name, sha in CLOCK_HOOKS.items():
        saved = KERNEL / ".yunluo-original" / name
        if not saved.exists():
            if hashlib.sha256((KERNEL / name).read_bytes()).hexdigest() != sha:
                raise SystemExit(f"Modified kernel hook {name}, cannot import original")
            saved.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(KERNEL / name, saved)
    # Always apply to pristine files. Never stack patches on incremental builds.
    with tempfile.TemporaryDirectory(dir=KERNEL.parent) as staging:
        shutil.copytree(KERNEL / ".yunluo-original", staging, dirs_exist_ok=True)
        patches = [HERE / "arm64-lk.patch"]
        if ubuntu:
            patches.append(UBUNTU / "platform.patch")
        for patch in patches:
            subprocess.run(["patch", "-s", "--batch", "--fuzz=0", "-p1", "-d", staging,
                            "-i", patch], check=True)
        for name in HOOKS:
            update(Path(staging) / name, KERNEL / name)
    for name in ("yunluo-fdt.c", "yunluo-fdt.h"):
        update(HERE / name, KERNEL / "arch/arm64/kernel" / name)
    update((UBUNTU if ubuntu else HERE) / "yunluo.dts", KERNEL / "arch/arm64/kernel/yunluo.dts")
    if ubuntu:
        for name, directory in (("yunluo-log-store.c", "arch/arm64/kernel"),
                                ("clk-mt6789-ufs.c", "drivers/clk/mediatek"),
                                ("mediatek,mt6789-infracfg.h", "include/dt-bindings/clock")):
            update(UBUNTU / name, KERNEL / directory / name)
    for path in (HERE / "dts").glob("*.dts*"):
        update(path, KERNEL / "arch/arm64/boot/dts/mediatek" / path.name)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--ubuntu", action="store_true")
    prepare(parser.parse_args().ubuntu)
