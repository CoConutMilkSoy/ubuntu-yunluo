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
# Earlier managed trees lack backups for newly added driver hooks. Import
# them only if they match the pinned upstream source.
PLATFORM_HOOKS = {
    "drivers/iio/accel/Kconfig": "8951e5361fa7ff24918451b2cf89ac0eeff2d6f782d8743c233f83e0f56f27c6",
    "drivers/iio/accel/Makefile": "029911b13fc79ccd8225bc7da29ddd1e26528c842bd4f20facb367b39eabc71c",
    "drivers/input/misc/Kconfig": "68d9ddcd85092a43401cde5f18889f2d82bb24e6a13cc03d517d05d893a0b506",
    "drivers/input/misc/Makefile": "53680283e40ac39dbb9db0d6a883529092987170daa4d4d5c3a0ce9baa654e47",
    "drivers/usb/typec/wusb3801.c": "db1a846b785b0ebf3f40e30a933e08fdbfde325ded7c7e770a609a516bdc66d0",
    "drivers/power/supply/Kconfig": "416f7243500f0c7375d0856398601e1efdf34b8568392c88c75f62f955e5a0b2",
    "drivers/power/supply/Makefile": "c9c2fa9cfa4a27e60476fab2410252b50099035e567e02698e9a90b3aa3608b8",
    "drivers/media/platform/mediatek/Kconfig": "cb182c3514e52f4d8c3d3bdef9144654762d851fe1b37123b7e3aa6798f2136b",
    "drivers/media/platform/mediatek/Makefile": "518a7344a9f68a3ac0382af9ece4e3fd637f6091802aa6bc39d3ce0fac98d2dd",
    "include/net/bluetooth/hci.h": "556b6549f5662b74961699b890eb7066e6e9c8512d073b7a52ef5e7af8b58a9d",
    "net/bluetooth/hci_event.c": "a1a4f98e5301ce1f92af80a97e7854a8c6668c307348dea93d9d610bb6e409d1",
    "drivers/cpuidle/cpuidle-psci.c": "935e5c27320763886ae7c4c052a581e6f6fe2f651104dea139e8322c8833cc7a",
    "drivers/gpu/drm/sysfb/Makefile": "99e2e990913a148b6b5d9fadca01348a2d531b8d6f4b1de36f1d5b5a25ad2e39",
    "drivers/gpu/drm/sysfb/Kconfig": "45cd02c4e8d9d245d6197c09157a2502f8209fde057cdea347a961eb48d0c945",
    "drivers/memory/mtk-smi.c": "6a2b666d5175709b40122298fa11900bacebdb61e4bcb4f575a248efa5465450",
    "drivers/iommu/mtk_iommu.c": "d84ce81a447908c580787380163dc2ee720b814384bcdd22aa3a051c420fa694",
    "drivers/input/keyboard/mt6779-keypad.c": "de5e0238c48d7d0e3098387dabc53124b672c2d860380564ea653c4f364c0030",
    "drivers/usb/musb/mediatek.c": "28942c994245b6eb59cd19756fcf29acbb2c8b8eb4568b1a20cc5bb4b3a696ea",
    "drivers/rtc/rtc-mt6397.c": "b5863a3f205c06a438bf42dd1bdd2726c6bdec9257523b6fd84f78aa5c970424",
    "drivers/gpu/drm/panfrost/panfrost_devfreq.c": "a5a0ea7b6dccfab91ec0471c6ccabccfa3d1de678fe039335ad0fc026a5f31df",
    "drivers/gpu/drm/panfrost/panfrost_devfreq.h": "83695ea6fd657ccb8f5007caaa0632091eb7665ffd2368bfcaf210d8108e4381",
    "drivers/mfd/mt6397-core.c": "e632959bdf98af32eb354754063593cda5ed2d5c552ff6326835020052c15040",
    "drivers/video/backlight/ktz8866.c": "03b5936dd3eba62a3ac01bb7d99c6f8badd8703d342d22bcc5cfb27bb2e998eb",
    "drivers/i2c/busses/i2c-mt65xx.c": "6f2cb1a962169b6672d4f1ff97c157996cf99de4c2bfdb4f9b2181e9726e03ff",
    "drivers/thermal/mediatek/lvts_thermal.c": "58bbad81c22d5573c0fe3782e2199661802254fd0e3a96d8065e10ced13b800c",
    "drivers/regulator/mt6358-regulator.c": "ed08d4146908e19fdd6192f16cf8288c21ded3146a7c901adff82e77df8e7acf",
    "drivers/gpu/drm/panfrost/panfrost_device.c": "70e364b0039ffb82d8f5c85dbd4a679e59fecb3034356060fd4ac976bfc2df6d",
    "drivers/gpu/drm/panfrost/panfrost_drv.c": "15d29c2486bfc7befe80b458b6b2397adaed7cd3c3096f5b6c12cb0b5f3a34b6",
    "drivers/gpu/drm/panfrost/panfrost_device.h": "af6de931adbc4ab5c97cb11dd8d8a1cefe070251817e46a46583e0a765fc59ad",
    "drivers/cpufreq/mediatek-cpufreq-hw.c": "db892df6acf4d1042c4eab9f8a4ad4b6b1c931e635a6ccb9efbe5fd5b0ea4a33",
    "drivers/soc/mediatek/mtk-pmic-wrap.c": "d8bddafd8ba8241046d1c233cab348c0de6a44e40954199b54763fe27e330e6c",
    "drivers/pmdomain/mediatek/mtk-pm-domains.c": "bd047782fb3e31e29e6eacb15638562382fbd7a71732fe66f5ee68f889e25156",
    "drivers/gpu/drm/sysfb/simpledrm.c": "52715a10836649b3675759b06af9bacd436b885e23635cf56a6ad247ce6918bc",
    "drivers/phy/mediatek/phy-mtk-tphy.c": "50f060ba77f20550457894e8997780260ab1cc6b2165d571d55eda0487d50345",
    "drivers/clk/mediatek/Kconfig": "712eede24414e708c2b140e6860111b7f4f8f9f2ef356a2330286c3af1a2d351",
    "drivers/clk/mediatek/Makefile": "6af23f8e56cbb5e9fdda850fb8201f384053f89e8b3347aa8a6cd98239678b11",
    "drivers/pinctrl/mediatek/Kconfig": "7e16220bc47b9d53563097cf952dfefbd5ce5eccf4ac3e6054284cca9aed822f",
    "drivers/pinctrl/mediatek/Makefile": "2e637bfddaa8cbfdb62918e241ea7eeb797bda29940ebeb1ece9a1afb527da6f",
    "drivers/input/touchscreen/Kconfig": "9606ddc56f259e319dfb3774c3cadac6e3b5dab72ece0dab160f24cc3c1f535c",
    "drivers/input/touchscreen/Makefile": "e08beb5db2f7d1ad2af1db54213ab5f027c76bef58620fb4644630e003e97b97",
}
HOOKS = (
    "arch/arm64/Kconfig.platforms",
    "arch/arm64/kernel/Makefile",
    "arch/arm64/kernel/setup.c",
    "arch/arm64/boot/dts/mediatek/Makefile",
    *PLATFORM_HOOKS,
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


def prepare(ubuntu, installed=False):
    extract(KERNEL, "linux/kernel/v7.x/linux-7.4.tar.xz",
            "59e4a4492710120c2bbbb4308a230137d40e5c3addfda656ef443153f02c5db6")
    extract(GCC, "tools/crosstool/files/bin/x86_64/15.3.0/"
            "x86_64-gcc-15.3.0-nolibc-aarch64-linux.tar.xz",
            "56ee41da01c4aae80885565d440a65b8b75aa8502f198b5be6499d9ac060e0fc")
    for name, sha in PLATFORM_HOOKS.items():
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
            patches.extend([UBUNTU / "platform.patch", UBUNTU / "gpu-time.patch",
                            HERE / "wifi/hci.patch"])
        if installed:
            patches.extend([HERE / "camera/media.patch", HERE / "power/port.patch",
                            HERE / "motion/iio.patch"])
        for patch in patches:
            subprocess.run(["patch", "-s", "--batch", "--fuzz=0", "-p1", "-d", staging,
                            "-i", patch], check=True)
        for name in HOOKS:
            update(Path(staging) / name, KERNEL / name)
        if installed:
            for name, directory in (("bma4xy-spi.c", "drivers/iio/accel"),
                                    ("yunluo-tablet-mode.c", "drivers/input/misc")):
                update(HERE / "motion" / name, KERNEL / directory / name)
            power = HERE / "power"
            target = KERNEL / "drivers/power/supply/yunluo"
            target.mkdir(exist_ok=True)
            for name in ("yunluo-usb-power.c", "otg.h", "charge.h", "l83-policy.h", "l83-port.h"):
                update(power / name, target / name)
            for name in ("l83-port.h", "wusb3801-yunluo.h"):
                update(power / name, KERNEL / "drivers/usb/typec" / name)
            camera = HERE / "camera"
            target = KERNEL / "drivers/media/platform/mediatek/yunluo"
            target.mkdir(exist_ok=True)
            for name in ("Kconfig", "Makefile", "yun-camera.c", "yun-sensors.c",
                         "yun-video.c", "yun-isp.c", "redmi-camera.h", "redmi-isp.h", "redmi-af.h"):
                update(camera / name, target / name)
            out = ROOT / "build/mainline/ubuntu/camera/iqfiles"
            for name, args in (("tables", []), ("preview", [out])):
                generator = "profiles" if name == "preview" else "tables"
                header = Path(staging) / (name + ".h")
                with header.open("w") as f:
                    subprocess.run(["python3", camera / (generator + ".py"), *args],
                                   stdout=f, check=True)
                update(header, target / header.name)
    for name in ("yunluo-fdt.c", "yunluo-fdt.h"):
        update(HERE / name, KERNEL / "arch/arm64/kernel" / name)
    update((HERE / "install" if installed else UBUNTU if ubuntu else HERE) / "yunluo.dts", KERNEL / "arch/arm64/kernel/yunluo.dts")
    if ubuntu:
        for name, directory in (("yunluo-log-store.c", "arch/arm64/kernel"),
                                ("clk-mt6789.c", "drivers/clk/mediatek"),
                                ("simpledrm-yunluo.h", "drivers/gpu/drm/sysfb"),
                                ("yunluo-display.c", "drivers/gpu/drm/sysfb"),
                                ("ktz8866-yunluo.h", "drivers/video/backlight"),
                                ("mt6789-lvts.h", "drivers/thermal/mediatek"),
                                ("panfrost-mt6789.h", "drivers/gpu/drm/panfrost"),
                                ("mt6789-gpu-dvfs.h", "drivers/gpu/drm/panfrost"),
                                ("mt6789-pm-domains.h", "drivers/pmdomain/mediatek"),
                                ("pinctrl-mt6789.c", "drivers/pinctrl/mediatek"),
                                ("pinctrl-mtk-mt6789.h", "drivers/pinctrl/mediatek"),
                                ("novatek-nt36523.c", "drivers/input/touchscreen"),
                                ("novatek-nt36523.h", "drivers/input/touchscreen"),
                                ("mediatek,mt6789-infracfg.h", "include/dt-bindings/clock")):
            update(UBUNTU / name, KERNEL / directory / name)
    for path in (HERE / "dts").glob("*.dts*"):
        update(path, KERNEL / "arch/arm64/boot/dts/mediatek" / path.name)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--ubuntu", action="store_true")
    parser.add_argument("--installed", action="store_true")
    args = parser.parse_args()
    prepare(args.ubuntu or args.installed, args.installed)
