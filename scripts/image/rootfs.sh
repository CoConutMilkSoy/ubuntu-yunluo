#!/usr/bin/env bash
# Executed in one fakeroot session. No mount, chroot, user emulation or APT.
set -Eeuo pipefail
work=$1; uuid=$2; k=$3
[[ -n ${FAKEROOTKEY:-} && $work == "$OUT"/stage.* && ! -e $work/system ]]
r=$work/system; img=$work/release/rootfs.ext4
[[ ! -e $img && ! -L $img ]]
base=runtime/base/ubuntu-26.04-gnome50-arm64.tar.zst
python3 scripts/image/base.py check
mkdir -m 755 "$r"
tar --zstd --numeric-owner --same-owner --same-permissions --xattrs --xattrs-include='*' -xf "$base" -C "$r"
python3 scripts/image/base.py validate "$r"
bash scripts/image/populate.sh "$work" "$uuid" "$k"
for f in /usr/bin/gnome-shell /usr/sbin/gdm3 /etc/yunluo-installed; do
 debugfs -R "stat $f" "$img" 2>/dev/null |grep 'Type: regular'
done
