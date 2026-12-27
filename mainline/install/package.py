#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Build a separate on-disk driver package. No target filesystem is mounted."""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
UBUNTU = HERE.parent / "ubuntu"
OUT = ROOT / "build/mainline/ubuntu"
OBJ = OUT / "linux"
BASE = "yunluo-mainline-" + (HERE / "revision").read_text().strip()
RELEASE = "7.4.0-" + BASE


def sha(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()


def radio_firmware():
    checks = (ROOT / "runtime/SHA256SUMS").read_text().splitlines()
    for name in ("WMT_SOC.cfg", "wifi.cfg", "txpowerctrl.cfg",
                 "WIFI_RAM_CODE_soc2_2_1d_1.bin", "soc2_2_ram_mcu_1d_1_hdr.bin",
                 "soc2_2_ram_wifi_1d_1_hdr.bin", "soc2_2_ram_bt_1d_1_hdr.bin"):
        source = ROOT / "runtime/firmware" / name
        if f"{sha(source)}  firmware/{name}" not in checks:
            raise SystemExit(f"Radio firmware digest mismatch for {name}")
        yield source


def install_file(src, dst, mode=0o644):
    dst.parent.mkdir(exist_ok=True, parents=True)
    shutil.copyfile(src, dst)
    dst.chmod(mode)


def package(dest, build_id):
    with tempfile.TemporaryDirectory(dir=OUT) as temp:
        root = Path(temp)
        lib = root / "usr/lib"
        lib.mkdir(parents=True)
        (root / "lib").symlink_to("usr/lib")
        modules = lib / "modules" / RELEASE
        base = lib / BASE
        base.mkdir()
        assert (OBJ / "include/config/kernel.release").read_text().strip() == RELEASE
        order = (OBJ / "modules.order").read_text().splitlines()
        names = []
        for line in order:
            ko = Path(line).with_suffix(".ko")
            install_file(OBJ / ko, modules / "kernel" / ko)
            names.append("kernel/" + str(ko))
        (modules / "modules.order").write_text("\n".join(names) + "\n")
        for f in ("modules.builtin", "modules.builtin.modinfo"):
            install_file(OBJ / f, modules / f)
        for name in ("btif_drv", "wmt_drv", "mt6631-stp",
                     "wlan_drv_gen4m_6789", "yun_guard"):
            ko = name + ".ko"
            folder = OUT / "guard" if name == "yun_guard" else OUT.parent / "radio"
            install_file(folder / ko, modules / "extra" / ko)
        install_file(OUT.parent / "power/mt6358_battery.ko", modules / "extra/mt6358_battery.ko")
        install_file(OUT / "motion/yunluo-bma4xy.ko", modules / "extra/yunluo-bma4xy.ko")
        camera = OUT / "camera"
        install_file(camera / "redmiaiq", base / "camera/redmiaiq", 0o755)
        for name in ("gc08a3.json", "hi846.json", "fields.json"):
            install_file(camera / "iqfiles" / name, base / "camera/iqfiles" / name)
        audio = OUT.parent / "audio/staging"
        subprocess.run(["sha256sum", "--quiet", "-c", "SHA256SUMS"], cwd=audio, check=True)
        for ko in audio.glob("*.ko"):
            install_file(ko, modules / "extra" / ko.name)
        fw = ROOT / "runtime/firmware/sipa.bin"
        if f"{sha(fw)}  firmware/sipa.bin" not in (ROOT / "runtime/SHA256SUMS").read_text().splitlines():
            raise SystemExit("SIPA firmware digest mismatch")
        install_file(fw, lib / "firmware" / RELEASE / "sipa.bin")
        subprocess.run(["depmod", "-b", root, "-F", OBJ / "System.map", "-e", RELEASE],
                       check=True)
        for name in ("mt6789-isp6s", "videobuf2-dma-contig", "mtk_iommu", "mtk-smi",
                     "yunluo-bma4xy", "mt6779-keypad", "mtk-pmic-keys", "panfrost", "mtk-pmic-wrap", "yun_guard", "wlan_drv_gen4m_6789",
                     "mt6631-stp", "mediatek", "novatek-nt36523", "mt6358_battery",
                     "yunluo-usb-power", "wusb3801", "mt6359-auxadc", "rtc-mt6397",
                     "snd-soc-mt6366", "snd-soc-mt6789-afe", "snd-soc-sipa", "mt6789-mt6366"):
            subprocess.run(["modprobe", "-d", root, "-S", RELEASE, "--show-depends", name],
                           check=True, stdout=subprocess.DEVNULL)
        for f in ("regulatory.db", "regulatory.db.p7s"):
            install_file(HERE.parent / "wifi/regdb" / f, lib / "firmware" / RELEASE / f)
        for fw in radio_firmware():
            install_file(fw, lib / "firmware" / RELEASE / fw.name)
        for f in ("platform", "radio", "bluetooth", "power", "audio"):
            install_file(HERE / f, base / f, 0o755)
        install_file(HERE.parent / "wifi/nvdata", base / "nvdata", 0o755)
        install_file(HERE / "charge-cycles.py", base / "charge-cycles.py")
        install_file(HERE / "session-display.py", base / "session-display.py")
        install_file(UBUNTU / "lid-backlight.py", base / "lid-backlight.py")
        install_file(HERE / "generator", lib / "systemd/system-generators" / BASE, 0o755)
        install_file(HERE / "shell.conf",
                     lib / "systemd/user/org.gnome.Shell@.service.d/101-yunluo-redraw.conf")
        for unit in (HERE / "units").glob("*.service"):
            dest_unit = base / "units" / unit.name
            dest_unit.parent.mkdir(exist_ok=True)
            dest_unit.write_text(unit.read_text().replace("@BASE@", BASE))
        usb = (UBUNTU / "usb-debug").read_text().split("step=sshd\n")[0]
        assert "report network" in usb and "insmod /usr/lib/yunluo-mainline-test/mediatek.ko" in usb
        usb = usb.replace("insmod /usr/lib/yunluo-mainline-test/mediatek.ko", "modprobe mediatek")
        (base / "usb").write_text(usb.replace("temporary Ubuntu overlay", "installed Ubuntu system") +
                                   "trap - EXIT\n")
        (base / "usb").chmod(0o755)
        ordered = ("mtk-pmic-wrap mt6397 mt6358-regulator mediatek mediatek-cpufreq-hw "
                   "lvts_thermal panfrost ktz8866 i2c-mt65xx btif_drv wmt_drv "
                   "wlan_drv_gen4m_6789 mt6631_stp mt6358_battery yunluo-usb-power wusb3801 "
                   "mt6359-auxadc rtc-mt6397 mt635x-efuse snd-soc-mt6366 "
                   "snd-soc-mt6789-afe snd-soc-sipa mt6789-mt6366 mtk-sp-spk-amp "
                   "mtk-afe-external mt6789-isp6s").split()
        (base / "ordered.conf").write_text("".join(f"blacklist {n}\n" for n in ordered))
        (base / "build-id").write_text(build_id)
        install_file(OBJ / ".config", root / "boot" / ("config-" + RELEASE))
        install_file(OBJ / "System.map", root / "boot" / ("System.map-" + RELEASE), 0o600)
        install_file(dest / "Image.gz", root / "boot" / ("vmlinuz-" + RELEASE))
        install_file(dest / "mt6789-xiaomi-yunluo-installed.dtb",
                     root / "boot" / ("yunluo-" + RELEASE + ".dtb"))
        files = [p for p in sorted(root.rglob("*")) if p.is_file()]
        (base / "SHA256SUMS").write_text("".join(f"{sha(p)}  {p.relative_to(root)}\n"
                                                 for p in files))
        # No directory records: extraction must never change the owning system's modes.
        subprocess.run(["tar", "--format=gnu", "--owner=0", "--group=0", "--mtime=@0",
                        "-cf", dest / "yunluo-mainline-root.tar", "-C", root,
                        *[str(p.relative_to(root)) for p in [*files, base / "SHA256SUMS"]]], check=True)
