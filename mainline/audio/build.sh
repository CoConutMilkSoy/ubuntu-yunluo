#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Build downstream MT6789 ALSA modules against the matching mainline headers.
set -euo pipefail
cd "$(dirname "$0")/../.."
k=$PWD/kernel/linux-7.4
b=${AUDIO_KERNEL_OUT:-$PWD/build/mainline/ubuntu/linux}
v=$PWD/kernel/vic/sound/soc
out=$PWD/build/mainline/audio
mkdir -p "$out"
test -s "$b/Module.symvers"
grep -qx CONFIG_SND_SOC=m "$b/.config"
x=$(mktemp -d "$out/port.XXXXXXXX")
trap 'rm -rf -- "$x"' EXIT
mkdir -p "$x"/{codecs,mediatek}
cp -r "$v"/mediatek/{mt6789,common} "$x/mediatek/"
cp -r "$v"/codecs/sia81xx "$x/codecs/"
cp "$v"/codecs/{mt6358.c,mt6358.h,mt6358-accdet.h} "$x/codecs/"
patch -s --batch --fuzz=0 "$x/codecs/mt6358.c" <patches/kernel-mt6366-mic.diff
cp kernel/vic/drivers/nvmem/mt635x-efuse.c "$x/"
patch -s --batch --fuzz=0 -p1 -d "$x" <mainline/audio/linux74.patch
echo 'obj-m := mt635x-efuse.o mediatek/common/ mediatek/mt6789/ codecs/ codecs/sia81xx/' >"$x/Makefile"
printf '%s\n' 'obj-m := snd-soc-mt6366.o' 'snd-soc-mt6366-y := mt6358.o' >"$x/codecs/Makefile"
make -s -C "$k" O="$b" M="$x" -j"${JOBS:-3}" \
    KCFLAGS="-I$x/mediatek/common -I$x/codecs/sia81xx" \
    CONFIG_SND_SOC_MT6789=m CONFIG_SND_SOC_MT6789_MT6366=m \
    CONFIG_SND_SOC_MEDIATEK=m CONFIG_SND_SOC_MTK_SRAM=m \
    CONFIG_SND_SOC_MTK_SMART_PHONE=m modules
mkdir -p "$out/staging"
cp "$x"/mt635x-efuse.ko "$x"/mediatek/{mt6789,common}/*.ko "$x"/codecs/{,sia81xx/}*.ko "$out/staging/"
(cd "$out/staging" && sha256sum ./*.ko >SHA256SUMS && sha256sum -c SHA256SUMS)
