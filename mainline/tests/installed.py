#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Exercise the production kernel and initramfs on a private writable qcow2."""
import os
from pathlib import Path
import subprocess
import tempfile

from boot import INITRD
from handoff import BOARD, OUT, require, put
from ubuntu import DISK, QEMU, prepare

BASE = "yunluo-mainline-" + (Path(__file__).resolve().parents[1] / "install/revision").read_text().strip()
IMAGE = BOARD.parent / "yunluo-ubuntu-installed.img"
PACKAGE = BOARD.parent / "yunluo-mainline-root.tar"
ID = (BOARD.parent / "build-id").read_text().strip()

# Only the staging boot gets this extra init. The subsequent two runs boot
# the unmodified v4 payload from disk, with a test unit on the guest root.
STAGE = """#!/yunluo/sh
set -eu
bb=/yunluo/busybox
$bb mount -t devtmpfs devtmpfs /dev
$bb mount -t proc proc /proc
$bb mount -t sysfs sysfs /sys
$bb grep -aq 'linux,dummy-virt' /sys/firmware/devicetree/base/compatible
$bb mkdir /guest
for n in $($bb seq 1 100); do
    [ ! -b /dev/vda1 ] || break
    $bb usleep 50000
done
$bb mount -t ext4 /dev/vda1 /guest
$bb tar -xf /provision.tar -C /guest
$bb mkdir /guest/var/lib/snapshot-qa
$bb tar -xf /snapshot.tar -C /guest/var/lib/snapshot-qa
echo '/dev/vda1 / ext4 defaults,noatime,errors=remount-ro 0 1' >/guest/etc/fstab
$bb cp /persist-check /guest/usr/local/sbin/persist-check
$bb cp /persist-check.service /guest/etc/systemd/system/persist-check.service
$bb sync
$bb umount /guest
echo 'YUNLUO_QA provisioned'
$bb poweroff -f
"""
CHECK = """#!/bin/sh
set -eu
test "$(cat /proc/1/comm)" = systemd
systemctl -q is-active systemd-remount-fs.service
test "$(findmnt -n -o FSTYPE /)" = ext4
test "$(findmnt -n -o SOURCE /)" = /dev/vda1
test "$(uname -r)" = 7.4.0-@BASE@
grep -qx 'CONFIG_RTC_HCTOSYS=y' /boot/config-$(uname -r)
grep -qx 'CONFIG_RTC_HCTOSYS_DEVICE="rtc0"' /boot/config-$(uname -r)
for name in mtk-pmic-wrap mt6397 rtc-mt6397; do
    grep -q "/$name.ko$" "/lib/modules/$(uname -r)/modules.builtin"
done
test -x /usr/lib/@BASE@/nvdata
test -s /usr/lib/firmware/7.4.0-@BASE@/txpowerctrl.cfg
test ! -e /usr/lib/@BASE@/bt_bridge_syncfix.py
test ! -e /usr/lib/@BASE@/wmt_launcher.py
test ! -e /usr/lib/@BASE@/otg
test ! -e /usr/lib/@BASE@/units/yunluo-mainline-otg.service
grep -qx 'CONFIG_INPUT_YUNLUO_TABLET_MODE=y' /boot/config-$(uname -r)
test ! -e "/lib/modules/$(uname -r)/extra/yunluo-bma4xy.ko"
modprobe --show-depends spi:yunluo-bma4xy | grep -q 'kernel/drivers/iio/accel/bma4xy-spi.ko'
for module in wusb3801 yunluo-usb-power bma4xy-spi; do
    modprobe --show-depends "$module" >/dev/null
    modinfo -n "$module" | grep -q '/kernel/drivers/'
done
command -v debugfs >/dev/null
cd /
sha256sum --quiet -c /usr/lib/@BASE@/SHA256SUMS
camera=/usr/lib/@BASE@/camera
test ! -e "$camera/worker.py"
if grep -q '@[A-Z]*@' /usr/lib/@BASE@/units/*.service; then exit 1; fi
grep -qx 'ExecStart=/usr/lib/@BASE@/camera/redmiaiq' /usr/lib/@BASE@/units/yunluo-mainline-camera.service
"$camera/redmiaiq" --check --defaults "$camera/iqfiles" --iq-dir "$camera/iqfiles"
if test -f /var/lib/snapshot-qa/install; then
    bash /var/lib/snapshot-qa/install
    bash /var/lib/snapshot-qa/install
    rm -rf -- /var/lib/snapshot-qa
fi
test "$(dpkg-query -W -f='${Version}' gnome-snapshot)" = 50.0-0ubuntu1+yunluo1
test -x /usr/bin/snapshot && test -f /usr/share/snapshot/resources.gresource
test -z "$(dpkg -V gnome-snapshot)"
grep -q 'serde_json' /usr/share/doc/gnome-snapshot/copyright
if ldd /usr/bin/snapshot | grep -q 'not found'; then exit 1; fi
test -z "$(dpkg --audit)"
for module in wlan_drv_gen4m_6789 mt6631-stp mt6789-isp6s videobuf2-dma-contig mtk_iommu mtk-smi bma4xy-spi mt6779-keypad mtk-pmic-keys mt6789-mt6366; do
    modprobe --show-depends "$module" >/dev/null
done
test ! -e /run/systemd/generator.early/yunluo-mainline-platform.service
if test -f /var/lib/test-yunluo-persistence; then
    cmp /var/lib/test-yunluo-persistence /usr/lib/@BASE@/build-id
    echo 'YUNLUO_QA readback-ok'
else
    cp /usr/lib/@BASE@/build-id /var/lib/test-yunluo-persistence
    sync
    echo 'YUNLUO_QA written'
fi
""".replace("@BASE@", BASE)
UNIT = """[Unit]
Description=Verify persistent root
SuccessAction=poweroff
FailureAction=poweroff
[Service]
Type=oneshot
StandardOutput=journal+console
StandardError=journal+console
ExecStart=/usr/local/sbin/persist-check
"""


def boot(tmp, args, name, expected):
    path = OUT / f"qemu-installed-{name}.log"
    with path.open("wb") as log:
        subprocess.run(QEMU + ["-machine", "virt,gic-version=3",
                       "-device", f"loader,file=initrd,addr={INITRD:#x},force-raw=on",
                       "-dtb", "test.dtb", "-append", args,
                       "-drive", "if=none,id=ubuntu,format=qcow2,file=test.qcow2",
                       "-device", "virtio-blk-device,drive=ubuntu"],
                       cwd=tmp, stdout=log, stderr=subprocess.STDOUT, timeout=250, check=True)
    data = path.read_bytes()
    require(expected.encode() in data and b"Kernel panic" not in data and
            b"reboot: Power down" in data, f"QEMU installed {name} failed, see {path}")
    if name in ("write", "read"):
        require(f"installed root=ext4 rw=1 build={ID}".encode() in data, "wrong rw root")
    print("QEMU installed", name, "OK", flush=True)


def main():
    with tempfile.TemporaryDirectory(dir=OUT) as folder:
        tmp = Path(folder)
        args = prepare(tmp, IMAGE).replace("loglevel=5", "loglevel=7")
        args += " systemd.unit=persist-check.service systemd.mask=systemd-networkd-wait-online.service"
        subprocess.run(["qemu-img", "create", "-q", "-f", "qcow2", "-F", "raw",
                        "-b", DISK, tmp / "test.qcow2"], check=True)
        boot(tmp, args, "unprovisioned", "installed failed=identity")
        raw = (tmp / "initrd").read_bytes()
        (tmp / "yunluo").mkdir()
        for name, data in (("yunluo/qa", STAGE), ("persist-check", CHECK),
                           ("persist-check.service", UNIT)):
            p = tmp / name
            p.write_text(data)
            p.chmod(0o755 if name != "persist-check.service" else 0o644)
        os.link(PACKAGE, tmp / "provision.tar")
        os.link(PACKAGE.with_name("yunluo-snapshot.tar"), tmp / "snapshot.tar")
        prefix = subprocess.check_output(["cpio", "--quiet", "-o", "-H", "newc", "--owner=0:0"],
                    input=b"yunluo\nyunluo/qa\npersist-check\npersist-check.service\nprovision.tar\nsnapshot.tar\n",
                    cwd=tmp)
        (tmp / "initrd").write_bytes(prefix + raw)
        put(tmp / "test.dtb", "/chosen", "linux,initrd-end", hex(INITRD + len(raw) + len(prefix)))
        boot(tmp, args.replace("rdinit=/yunluo/init", "rdinit=/yunluo/qa"),
             "stage", "YUNLUO_QA provisioned")
        (tmp / "initrd").write_bytes(raw)
        put(tmp / "test.dtb", "/chosen", "linux,initrd-end", hex(INITRD + len(raw)))
        boot(tmp, args, "write", "YUNLUO_QA written")
        boot(tmp, args, "read", "YUNLUO_QA readback-ok")


if __name__ == "__main__":
    main()
