#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Build modules separately, so failures never replace the known-good boot image.
set -euo pipefail
cd "$(dirname "$0")/../.."
export ARCH=arm64 LOCALVERSION= LC_ALL=C
export CROSS_COMPILE="$PWD/toolchains/gcc-15.3.0-nolibc/aarch64-linux/bin/aarch64-linux-"
b=$PWD/build/mainline/ubuntu/linux
v=$PWD/mainline/wifi/vendor
src=$PWD/kernel/linux-7.4
out=$PWD/build/mainline/radio
test -s "$b/Module.symvers"
grep -Eqx '7[.]4[.]0-yunluo-mainline(-[0-9]+)?' "$b/include/config/kernel.release"
grep -qx 'CONFIG_CFG80211=m' "$b/.config"
grep -qx 'CONFIG_MMC=m' "$b/.config"
mkdir -p "$out"
exec 8>"$out/.lock"
flock 8
pmic=("$b"/drivers/regulator/mt6358-regulator.ko)
if grep -qx 'CONFIG_MTK_PMIC_WRAP=m' "$b/.config"; then
    pmic+=("$b"/drivers/{soc/mediatek/mtk-pmic-wrap,mfd/mt6397}.ko)
fi
stamp=$({
    sha256sum "$b"/{.config,Module.symvers,include/config/kernel.release} packaging/connectivity.lock
    sha256sum "${pmic[@]}" \
        "$b"/net/{wireless/cfg80211,rfkill/rfkill}.ko "$b/drivers/mmc/core/mmc_core.ko"
    find mainline/wifi -type f -print0 | sort -z | xargs -0 sha256sum
    "${CROSS_COMPILE}gcc" --version
} | sha256sum | cut -d' ' -f1)
if [[ -f $out/stamp && $(cat "$out/stamp") == "$stamp" ]] &&
        (cd "$out" && sha256sum --quiet -c SHA256SUMS); then
    echo "Verified cached MT6789 radio modules"
    exit 0
fi
x=$(mktemp -d "$out/modules.XXXXXXXX")
trap 'rm -rf -- "$x"' EXIT
while read -r n rev; do
    case "$n" in common|wlan_gen4m) ;; *) continue ;; esac
    repo="kernel/external/connectivity/$n"
    if ! git -C "$repo" cat-file -e "$rev^{commit}" 2>/dev/null; then
        project=$n
        if [[ $n == wlan_gen4m ]]; then project=wlan_core_gen4m; fi
        repo="$out/sources/$n"
        git init -q --bare "$repo"
        if ! git -C "$repo" cat-file -e "$rev^{commit}" 2>/dev/null; then
            git -C "$repo" fetch --depth=1 "https://github.com/xiaomi-mt6789-devs/kernel_mediatek-modules_connectivity_$project.git" "$rev"
        fi
    fi
    mkdir "$x/$n"
    git -C "$repo" archive "$rev" | tar -xf - -C "$x/$n"
done < packaging/connectivity.lock
cp -r "$v/btif/common" "$x/btif"
cp mainline/wifi/yunluo-cfg80211.h "$x/wlan_gen4m/os/linux/"
cp mainline/wifi/{yunluo-wmt,axi-adapter}.c "$x/common/"
cp mainline/wifi/yunluo-rom.h "$x/common/common_main/core/"
mkdir "$x/bluetooth"
cp mainline/wifi/mt6631-stp.c "$x/bluetooth/"
printf 'obj-m += mt6631-stp.o\nccflags-y += -DMTK_WCN_WMT_STP_EXP_SYMBOL_ABSTRACT -DWMT_IDC_SUPPORT=0\n' >"$x/bluetooth/Makefile"
export KCFLAGS="-I$x/btif/inc -I$x/btif/plat_inc -I$v/include -I$v/include/mt-plat -I$v/connectivity/common
-I$x/common/common_main/include -I$x/common/common_main/linux/include -I$x/common/debug_utility -I$PWD/mainline/wifi
-DCONFIG_MTK_COMBO_CHIP_CONSYS_6789=1 -DCONFIG_MTK_COMBO_MODULE=1 -DCONFIG_MTK_BTIF_MODULE=1 -DCONFIG_MTK_COMBO_WIFI_MODULE=1"
KCFLAGS=${KCFLAGS//$'\n'/ }
for n in btif common bluetooth wlan_gen4m; do
    if [[ $n != bluetooth ]]; then
        patch -s --batch --fuzz=0 -p1 -d "$x/$n" <"mainline/wifi/$n.patch"
    fi
    dir="$x/$n"
    extra=()
    case "$n" in
        common) extra=("KBUILD_EXTRA_SYMBOLS=$x/btif/Module.symvers") ;;
        bluetooth) extra=("KBUILD_EXTRA_SYMBOLS=$x/common/Module.symvers") ;;
        wlan_gen4m) extra=(MODULE_NAME=wlan_drv_gen4m_6789
            "KBUILD_EXTRA_SYMBOLS=$x/common/Module.symvers") ;;
    esac
    make -s -C "$src" O="$b" M="$dir" KERNEL_SRC="$src" KERNEL_OUT="$b" \
        CONFIG_MTK_BTIF=m CONFIG_MTK_COMBO=m CONFIG_MTK_COMBO_WIFI=m \
        CONFIG_MTK_COMBO_CHIP_CONSYS_6789=y DRIVER_ROOT="$x/$n" \
        CONFIG_MTK_COMBO_WIFI_HIF=axi "${extra[@]}" \
        MTK_COMBO_CHIP=SOC2_1X1 WLAN_CHIP_ID=6789 MTK_ANDROID_WMT=y \
        MTK_WLAN_SERVICE=yes WIFI_IP_SET=1 MTK_ANDROID_EMI=y MTK_PLATFORM=mt6789 \
        TARGET_BOARD_PLATFORM_WMT=mt6789 -j"${JOBS:-3}" modules
done
if grep -qx 'CONFIG_MTK_PMIC_WRAP=y' "$b/.config"; then
    for old in "$out/mtk-pmic-wrap.ko" "$out/mt6397.ko"; do
        if [[ -f $old ]]; then unlink "$old"; fi
    done
fi
cp "${pmic[@]}" \
    "$x"/*/*.ko "$b"/net/{wireless/cfg80211,rfkill/rfkill}.ko "$b/drivers/mmc/core/mmc_core.ko" "$out/"
rm -f "$out"/{bt_drv_connac1x,wmt_chrdev_wifi,connadp}.ko
(cd "$out" && sha256sum ./*.ko > SHA256SUMS)
printf '%s\n' "$stamp" >"$out/stamp"
