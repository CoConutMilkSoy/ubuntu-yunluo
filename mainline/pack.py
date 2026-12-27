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


def pack_snapshot(runtime, checks, output):
    """Ship the camera with a complete, pinned offline package set."""
    names = [line.split("  ", 1)[1] for line in checks if "  snapshot/" in line]
    if not names or not any(n.startswith("snapshot/gnome-snapshot_") for n in names):
        raise SystemExit("Missing GNOME Camera packages")
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        files = [HERE / "install/snapshot"]
        for name in names:
            src = runtime / name
            if (src.parent != runtime / "snapshot" or src.suffix != ".deb" or
                    f"{digest(src)}  {name}" not in checks):
                raise SystemExit(f"GNOME Camera package failed verification: {name}")
            files.append(src)
        for src in files:
            shutil.copyfile(src, Path(tmp) / (src.name if src.suffix else "install"))
        subprocess.run(["tar", "--format=gnu", "--owner=0", "--group=0", "--mtime=@0",
                        "--mode=0644", "--sort=name", "-cf", output.resolve(), "-C", tmp,
                        "install", *sorted(src.name for src in files[1:])], check=True)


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


def pack_modules(kernel, target, modules, skip):
    """Include in-tree module dependencies in insmod order, once per boot."""
    def key(name):
        return name.replace("-", "_")

    paths = {key(path.stem): path for path in kernel.rglob("*.ko")}
    seen = {key(name) for name in skip}
    ordered = []

    def visit(name):
        if key(name) in seen:
            return
        seen.add(key(name))
        path = paths[key(name)]
        deps = subprocess.check_output(["modinfo", "-F", "depends", path], text=True)
        for dep in deps.strip().split(","):
            if dep:
                visit(dep)
        shutil.copyfile(path, target / path.name)
        ordered.append(path.name)

    for name in modules:
        visit(name)
    return ordered


def pack_radio(tree):
    from install.package import radio_firmware

    modules = ROOT / "build/mainline/radio"
    db = HERE / "wifi/regdb"
    radio = tree / "yunluo/radio"
    radio.mkdir()
    for folder in (modules, db):
        subprocess.run(["sha256sum", "--quiet", "-c", "SHA256SUMS"], cwd=folder, check=True)
    for name in ("rfkill", "cfg80211", "mmc_core", "mtk-pmic-wrap", "mt6397",
                 "mt6358-regulator", "btif_drv", "wmt_drv",
                 "wlan_drv_gen4m_6789"):
        shutil.copyfile(modules / (name + ".ko"), radio / (name + ".ko"))
    kernel = ROOT / "build/mainline/ubuntu/linux"
    shutil.copyfile(kernel.parent / "guard/yun_guard.ko", radio / "yun_guard.ko")
    bt = pack_modules(kernel, radio, ["bluetooth", "hidp", "rfcomm"], ["rfkill"])
    shutil.copyfile(modules / "mt6631-stp.ko", radio / "mt6631-stp.ko")
    (radio / "bluetooth.modules").write_text("\n".join([*bt, "mt6631-stp.ko", ""]))
    for name, roots in (("cpufreq", ["mediatek-cpufreq-hw"]), ("panfrost", ["panfrost"]),
                        ("backlight", ["i2c-mt65xx", "ktz8866"]),
                        ("thermal", ["lvts_thermal"])):
        order = pack_modules(kernel, radio, roots, [])
        (radio / (name + ".modules")).write_text("\n".join([*order, ""]))
    for name in ("regulatory.db", "regulatory.db.p7s"):
        shutil.copyfile(db / name, radio / name)
    for fw in radio_firmware():
        shutil.copyfile(fw, radio / fw.name)
    shutil.copyfile(HERE / "wifi/nvdata", radio / "nvdata")
    for name in ("radio-init", "wifi-ssh", "wifi-dispatch", "bt-init", "platform-init", "lid-backlight.py"):
        shutil.copyfile(HERE / "ubuntu" / name, radio / name)
    for path in radio.iterdir():
        path.chmod(0o644 if path.suffix in (".ko", ".py", ".db", ".p7s", ".modules",
                                           ".cfg", ".bin") else 0o755)
    manifest = "".join(f"{digest(p)}  {p.name}\n" for p in sorted(radio.iterdir()))
    (radio / "SHA256SUMS").write_text(manifest)


def build(ubuntu, development=False, installed=False):
    out = ROOT / ("build/mainline/ubuntu/images" if ubuntu else "build/mainline/images")
    image = "yunluo-ubuntu-test.img" if ubuntu else "yunluo-mainline-test.img"
    if development:
        if not ubuntu:
            raise SystemExit("--development requires --ubuntu")
        out = out.parent / "development"
        image = "yunluo-ubuntu-dev.img"
    dtb = "mt6789-xiaomi-yunluo-ubuntu.dtb" if ubuntu else "mt6789-xiaomi-yunluo.dtb"
    if installed:
        if not ubuntu or development:
            raise SystemExit("--installed requires --ubuntu and excludes --development")
        out = out.parent / "installed"
        dtb = "mt6789-xiaomi-yunluo-installed.dtb"
        image = "yunluo-ubuntu-installed.img"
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
            if development:
                (tree / "yunluo/development").touch()
                pack_radio(tree)
                files.append((HERE / "ubuntu/install-radio", "install-radio"))
            fw_dir = tree / "lib/firmware"
            fw_dir.mkdir(parents=True)
            for variant in ("01", "02"):
                name = f"novatek_nt36523_L83_fw{variant}.bin"
                source = runtime / "firmware" / name
                if f"{digest(source)}  firmware/{name}" not in checks:
                    raise SystemExit(f"runtime/firmware/{name} failed verification")
                shutil.copyfile(source, fw_dir / name)
            if installed:
                files.append((HERE / "install/root", "installed"))
            else:
                files.append((HERE / "ubuntu/probe", "probe"))
                files.append((HERE / "ubuntu/usb-debug", "usb-debug"))
                files.append((out.parent / "linux/drivers/usb/musb/mediatek.ko", "mediatek.ko"))
            files.append((out.parent / "linux/drivers/input/touchscreen/novatek-nt36523.ko",
                          "novatek-nt36523.ko"))
            if not installed:
                files.append((out.parent / "ram-snapshot", "ram-snapshot"))
        for src, name in files:
            dest = tree / "yunluo" / name
            shutil.copyfile(src, dest)
            dest.chmod(0o644 if name.endswith(".ko") else 0o755)
        if ubuntu:
            # Identify the actual kernel + initramfs, even if LK kept an old
            # successful log across a reset before the new kernel ran.
            identity = hashlib.sha256((out / "Image.gz").read_bytes())
            for path in sorted(tree.rglob("*")):
                if path.is_file():
                    identity.update(str(path.relative_to(tree)).encode() + b"\0")
                    identity.update(hashlib.sha256(path.read_bytes()).digest())
            build_id = identity.hexdigest()[:16] + "\n"
            (tree / "yunluo/build-id").write_text(build_id)
            (out / "build-id").write_text(build_id)
        (tree / "yunluo/sh").symlink_to("busybox")
        for path in tree.rglob("*"):
            os.utime(path, (0, 0), follow_symlinks=False)
        new = Path(staging) / image
        kernel = Path(staging) / "Image-lk.gz"
        lk_kernel(out, kernel)
        pack(tree, kernel, new, build_identity=b"yunluo@mainline")
        new.replace(out / image)
    outputs = ["Image.gz", dtb, image]
    if ubuntu:
        outputs.append("build-id")
    if installed:
        from install.package import package
        package(out, build_id)
        outputs.append("yunluo-mainline-root.tar")
        settings = "gnome-control-center_50.3-0ubuntu0.3+yunluo2_arm64.deb"
        src = runtime / "packages" / settings
        if f"{digest(src)}  packages/{settings}" not in checks:
            raise SystemExit("GNOME Control Center failed verification")
        shutil.copyfile(src, out / settings)
        outputs.append(settings)
        pack_snapshot(runtime, checks, out / "yunluo-snapshot.tar")
        outputs.append("yunluo-snapshot.tar")
    (out / "SHA256SUMS").write_text("".join(
        f"{digest(out / name)}  {name}\n" for name in outputs))
    print(out / image)


if __name__ == "__main__":
    # Repacking just the offline desktop bundle must not change cpio/tar
    # permissions or image digests relative to the regular build.sh path.
    os.umask(0o022)
    parser = argparse.ArgumentParser()
    parser.add_argument("--ubuntu", action="store_true")
    parser.add_argument("--development", action="store_true")
    parser.add_argument("--installed", action="store_true")
    args = parser.parse_args()
    build(args.ubuntu, args.development, args.installed)
