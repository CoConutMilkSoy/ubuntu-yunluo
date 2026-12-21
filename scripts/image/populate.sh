#!/usr/bin/env bash
set -Eeuo pipefail
work=$1; uuid=$2; k=$3
[[ -n ${FAKEROOTKEY:-} && $work == "$OUT"/stage.* && $uuid =~ ^[0-9a-f-]{36}$ && $k == "$KERNEL_RELEASE" ]]
r=$work/system; img=$work/release/rootfs.ext4
[[ -d $r && ! -e $img && ! -L $img ]]
mkdir -p "$r/config"
cp -r --no-preserve=ownership "$work/overlay/." "$r/"
printf 'UUID=%s / ext4 defaults,noatime,errors=remount-ro 0 1\n' "$uuid" >"$r/etc/fstab"
echo ubuntu >"$r/etc/hostname"
touch "$r/etc/cloud/cloud-init.disabled"
depmod -b "$r" -a "$k"
python3 scripts/image/account.py "$r"
systemctl --root="$r" enable yunluo-radio.service yunluo-wifi.service yunluo-bt.service yunluo-touch.service yunluo-backlight.service yunluo-backlight-module.service yunluo-audio.service
systemctl --root="$r" enable yun-otg-auto.service yunluo-camera.service yunluo-motion.service
systemctl --root="$r" --global enable yunluo-lid.service
systemctl --root="$r" is-enabled serial-getty@ttyGS0.service
systemctl --root="$r" is-enabled yun-otg-auto.service yunluo-camera.service yunluo-motion.service
[[ $(systemctl --root="$r" get-default) == graphical.target ]]
[[ -L $r/etc/systemd/system/display-manager.service ]]
touch "$r/etc/yunluo-installed"
truncate -s 8G "$img"
mke2fs -q -t ext4 -m 1 -O '^orphan_file' -L ubuntu-root -U "$uuid" -d "$r" "$img"
e2fsck -fn "$img"
[[ $(blkid -p -s UUID -o value "$img") == "$uuid" ]]
debugfs -R 'cat /etc/fstab' "$img" 2>/dev/null |grep -F "UUID=$uuid "
