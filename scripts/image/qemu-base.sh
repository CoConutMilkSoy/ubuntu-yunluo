#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
[[ $EUID != 0 ]] || { echo 'Run as a normal user'; exit 1; }
umask 022
mkdir -p build/base/boot
w=$(mktemp -d "$PWD/build/base/qemu.XXXXXXXX")
echo "QEMU workspace: $w"
key=/usr/share/keyrings/ubuntu-cloudimage-keyring.gpg
name=ubuntu-26.04-server-cloudimg-arm64-vmlinuz-generic
url=https://cloud-images.ubuntu.com/releases/resolute/release/unpacked
(cd build/base/boot
 for f in SHA256SUMS SHA256SUMS.gpg "$name";do
  if [[ ! -s $f ]];then curl -fsSL --max-time 300 "$url/$f" -o "$f.part";mv "$f.part" "$f";fi
 done
 gpgv --keyring "$key" SHA256SUMS.gpg SHA256SUMS
 grep -F " *$name" SHA256SUMS |sha256sum -c -)
(cd runtime; sha256sum --quiet -c SHA256SUMS; cd ubuntu;gpgv --keyring "$key" SHA256SUMS.gpg SHA256SUMS;grep -F ' *ubuntu-26.04-minimal-cloudimg-arm64-root.tar.xz' SHA256SUMS |sha256sum -c -)
mkdir -p "$w"/{root,pool,ram/{bin,dev,proc,sys,system,export}}
cp runtime/busybox "$w/ram/busybox";cp scripts/image/guest-init.sh "$w/ram/init";chmod 755 "$w/ram/"{init,busybox}
cp scripts/image/guest-install.sh "$w/pool/";cp --reflink=auto runtime/packages/*.deb "$w/pool/"
(cd "$w/ram"; find . -print0 |cpio --null -o --owner=0:0 -H newc --quiet >../initrd)
for pair in system:7G pool:768M export:5G;do truncate -s "${pair#*:}" "$w/${pair%:*}.raw";done
fakeroot -- bash -euc 'tar --numeric-owner --same-owner --same-permissions --xattrs -xJpf runtime/ubuntu/*arm64-root.tar.xz -C "$1/root"; sed -i -E "s#http://(archive|security)\\.ubuntu\\.com/ubuntu/#https://ports.ubuntu.com/ubuntu-ports/#g" "$1/root/etc/apt/sources.list.d/ubuntu.sources"; mke2fs -q -t ext4 -d "$1/root" "$1/system.raw"' bash "$w"
mke2fs -q -t ext4 -d "$w/pool" "$w/pool.raw"
mke2fs -q -t ext4 "$w/export.raw"
python3 scripts/image/extract-kernel.py "build/base/boot/$name" "$w/Image"
cd "$w"
timeout 5400 qemu-system-aarch64 -machine virt,accel=tcg -cpu max -m 3072 -smp 2 -no-reboot -display none -monitor none -serial stdio -nic none -kernel Image -initrd initrd -append 'console=ttyAMA0 rdinit=/init panic=1 loglevel=5 yunluo_base_builder=1' \
 -drive file=system.raw,format=raw,if=none,id=sysdisk -device virtio-blk-pci,drive=sysdisk,serial=yun-system \
 -drive file=pool.raw,format=raw,if=none,id=pool,readonly=on -device virtio-blk-pci,drive=pool,serial=yun-pool \
 -drive file=export.raw,format=raw,if=none,id=exportdisk -device virtio-blk-pci,drive=exportdisk,serial=yun-export 2>&1 |tee console.log
grep -q '^YUN-BASE-EXIT=0' console.log
e2fsck -fn export.raw
file=ubuntu-26.04-gnome50-arm64.tar.zst
debugfs -R 'dump /base.tar base.tar' export.raw
test -s base.tar
zstd -T2 -6 base.tar -o "$file"
sha256sum "$file" >SHA256SUMS
mkdir check
tar --no-same-owner --exclude='./dev/*' -xf base.tar -C check
python3 ../../../scripts/image/base.py validate check
echo "Verified desktop base: $PWD/$file"
