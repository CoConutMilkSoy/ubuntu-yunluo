#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
export PATH="$PWD/toolchains/clang-r416183b/bin:$PATH" ARCH=arm64 LLVM=1 LLVM_IAS=1 CROSS_COMPILE=aarch64-linux-gnu- KCFLAGS=-D__ANDROID_COMMON_KERNEL__ LOCALVERSION=-android12-9-gd92da041e3ad KBUILD_BUILD_USER=yunluo KBUILD_BUILD_HOST=resolute-lab
m=$PWD/out/resolute-gauge-build
s=kernel/vic/drivers/power/supply
rm -rf "$m"
mkdir "$m"
cp out/gauge/Makefile "$s"/mtk_battery*.c "$s"/mt6358-gauge.c "$m/"
patch --batch --fuzz=0 "$m/mtk_battery_daemon.c" <patches/kernel-gauge.diff
sed -i 's/bs_data->bms_psd.type = POWER_SUPPLY_TYPE_BATTERY;/bs_data->bms_psd.type = POWER_SUPPLY_TYPE_UNKNOWN;/' "$m/mtk_battery.c"
test "$(grep -c 'bs_data->bms_psd.type = POWER_SUPPLY_TYPE_UNKNOWN;' "$m/mtk_battery.c")" = 1
grep -n 'bms_psd.type' "$m/mtk_battery.c"
cmp "$m/mtk_battery_daemon.c" out/gauge/mtk_battery_daemon.c
make -C kernel/vic O="$PWD/out/resolute-vt" PYTHON=python3 -j2 M="$m" modules
llvm-strip --strip-debug "$m/mt6358_battery.ko" -o "$m/candidate.ko"
