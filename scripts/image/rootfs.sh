#!/usr/bin/env bash
# This script only creates a fresh filesystem image file, never a block device.
set -euo pipefail
work=$1; uuid=$2; k=$3
[[ $EUID == 0 && $work == "$OUT"/stage.* && ! -e $work/system ]] || exit 1
r=$work/system; img=$work/release/rootfs.ext4
mkdir "$r"
[[ ! -e $img && ! -L $img ]]
base=ubuntu-26.04-minimal-cloudimg-arm64-root.tar.xz
(cd runtime/ubuntu; gpgv --keyring /usr/share/keyrings/ubuntu-cloudimage-keyring.gpg SHA256SUMS.gpg SHA256SUMS; grep -F " *$base" SHA256SUMS |sha256sum -c -)
tar --numeric-owner --xattrs --acls -xJpf "runtime/ubuntu/$base" -C "$r"
mkdir -p "$r/config" "$r/pool"
cp -r --no-preserve=ownership "$work/overlay/." "$r/"
printf 'UUID=%s / ext4 defaults,noatime,errors=remount-ro 0 1\n' "$uuid" >"$r/etc/fstab"
echo ubuntu >"$r/etc/hostname"
echo '127.0.1.1 ubuntu' >>"$r/etc/hosts"
touch "$r/etc/cloud/cloud-init.disabled"
sed -i -E 's#http://(archive|security)\.ubuntu\.com/ubuntu/#https://ports.ubuntu.com/ubuntu-ports/#g' "$r/etc/apt/sources.list.d/ubuntu.sources"
grep -q 'ports.ubuntu.com' "$r/etc/apt/sources.list.d/ubuntu.sources"
# Isolate maintainer scripts from the host's network, /run and block devices.
bwrap --unshare-pid --unshare-net --unshare-ipc --unshare-uts --die-with-parent \
 --bind "$r" / --proc /proc --dev /dev --tmpfs /run --tmpfs /tmp \
 --ro-bind "$ROOT/runtime/packages" /pool --clearenv --setenv PATH /usr/sbin:/usr/bin:/sbin:/bin \
 --setenv HOME /root --setenv LC_ALL C --setenv DEBIAN_FRONTEND noninteractive \
 --chdir / /bin/bash -se -- "$k" <<'GUEST'
set -euo pipefail
[[ $(dpkg --print-architecture) == arm64 && ! -e /usr/sbin/policy-rc.d ]]
printf '#!/bin/sh\nexit 101\n' >/usr/sbin/policy-rc.d
chmod 755 /usr/sbin/policy-rc.d
mkdir /run/no-sources
touch /run/empty.list
set -- "$1" /pool/*.deb
[[ $# == 557 ]]
apt-get -o Dpkg::Use-Pty=0 -o Dir::Etc::sourcelist=/run/empty.list -o Dir::Etc::sourceparts=/run/no-sources -y --no-install-recommends --no-remove install /pool/*.deb
unlink /usr/sbin/policy-rc.d
[[ -z $(dpkg --audit) ]]
for p in gnome-shell gdm3 gnome-session bluez network-manager ibus-libpinyin;do [[ $(dpkg-query -W -f='${db:Status-Status}' "$p") == installed ]];done
[[ $(dpkg-query -W -f='${Version}' gnome-control-center) == '1:50.3-0ubuntu0.3+yunluo1' ]]
gnome-shell --version |grep 'GNOME Shell 50'
useradd -m -s /bin/bash -G sudo,video,render yunluo
usermod -aG video,render gdm
locale-gen zh_CN.UTF-8
update-locale LANG=zh_CN.UTF-8
depmod -a "$1"
systemctl --root=/ enable serial-getty@ttyGS0.service yunluo-radio.service yunluo-wifi.service yunluo-bt.service yunluo-touch.service yunluo-backlight.service yunluo-backlight-module.service NetworkManager.service bluetooth.service upower.service
if [[ ! -e /etc/systemd/system/display-manager.service ]]; then ln -s /usr/lib/systemd/system/gdm.service /etc/systemd/system/display-manager.service;fi
systemctl --root=/ set-default graphical.target
systemd-analyze verify graphical.target gdm.service yunluo-gpu.service yunluo-touch.service yunluo-bt.service serial-getty@ttyGS0.service
: > /etc/machine-id
touch /etc/yunluo-installed
GUEST
# Password is supplied interactively on the build host, never in the repository.
[[ -t 0 ]] || { echo 'Interactive terminal required for yunluo password' >&2; exit 1; }
bwrap --unshare-pid --unshare-net --bind "$r" / --dev /dev --proc /proc --tmpfs /run --clearenv --setenv PATH /usr/sbin:/usr/bin:/sbin:/bin --chdir / /usr/bin/passwd yunluo
truncate -s 8G "$img"
mke2fs -q -t ext4 -m 1 -O '^orphan_file' -L ubuntu-root -U "$uuid" -d "$r" "$img"
e2fsck -fn "$img"
[[ $(blkid -p -s UUID -o value "$img") == "$uuid" ]]
debugfs -R 'stat /usr/bin/gnome-shell' "$img" 2>/dev/null |grep 'Type: regular'
