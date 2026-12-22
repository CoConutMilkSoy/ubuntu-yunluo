#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Build a disposable, read-only GPT disk from the same Ubuntu ARM64 desktop base.
set -euo pipefail
cd -- "$(dirname -- "$0")/../.."
out="$PWD/build/mainline/ubuntu"
mkdir -p "$out"
base=runtime/base/ubuntu-26.04-gnome50-arm64.tar.zst
(cd runtime/base && sha256sum -c SHA256SUMS)
digest=$(sha256sum "$base" | cut -d ' ' -f 1)
disk="$out/ubuntu-$digest.raw"
if [[ -s $disk && -s $disk.recovery ]]; then exit 0; fi
stage=$(mktemp -d "$out/disk.XXXXXXXX")
trap 'rm -f -- "$stage/root.ext4" "$stage/test.raw" "$stage/marker" "$stage/recovery"; rmdir -- "$stage"' EXIT
truncate -s 5G "$stage/root.ext4"
mke2fs -q -t ext4 -b 4096 -m 1 -O '^orphan_file' -L ubuntu-test -d "$base" "$stage/root.ext4"
: > "$stage/marker"
debugfs -w -R "write $stage/marker /etc/yunluo-installed" "$stage/root.ext4"
debugfs -R 'stat /usr/lib/systemd/systemd' "$stage/root.ext4" 2>/dev/null | grep 'Type: regular'
debugfs -R 'stat /etc/yunluo-installed' "$stage/root.ext4" 2>/dev/null | grep 'Type: regular'
e2fsck -fn "$stage/root.ext4"
truncate -s $((5 * 1024 * 1024 * 1024 + 2 * 1024 * 1024)) "$stage/test.raw"
printf 'label: gpt\nstart=2048,size=10485760,type=linux,name="userdata"\n' |
    sfdisk --quiet "$stage/test.raw"
dd if="$stage/root.ext4" of="$stage/test.raw" bs=1M seek=1 conv=notrunc,sparse status=none
sfdisk --verify "$stage/test.raw"
# Produce a valid, checksummed superblock with an outstanding journal
# on the throw-away source. The normal test disk itself stays clean.
debugfs -w -R 'feature needs_recovery' "$stage/root.ext4"
dd if="$stage/root.ext4" bs=1024 skip=1 count=1 of="$stage/recovery" status=none
chmod 444 "$stage/test.raw" "$stage/recovery"
mv "$stage/recovery" "$disk.recovery"
mv "$stage/test.raw" "$disk"
