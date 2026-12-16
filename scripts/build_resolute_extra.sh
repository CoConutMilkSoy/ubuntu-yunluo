#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
export PATH="$PWD/toolchains/clang-r416183b/bin:$PATH" ARCH=arm64 LLVM=1 LLVM_IAS=1 CROSS_COMPILE=aarch64-linux-gnu- KCFLAGS=-D__ANDROID_COMMON_KERNEL__ LOCALVERSION=-android12-9-gd92da041e3ad KBUILD_BUILD_USER=yunluo KBUILD_BUILD_HOST=resolute-lab
b=$PWD/out/resolute-vt; x=$PWD/out/resolute-extra; test -s "$b/Module.symvers"
if test ! -d "$x";then
 mkdir "$x"
 for n in yun_guard yun_backlight;do mkdir "$x/$n";cp drivers/$n/Makefile drivers/$n/$n.c "$x/$n/";done
 mkdir "$x/gpu"; (cd out/panfrost-mt6789 && find . -type f \( -name '*.c' -o -name '*.h' -o -name Makefile -o -name Kbuild \) ! -name '*.mod.c' -exec cp --parents '{}' "$x/gpu/" \;)
 for n in common bt_mt66xx wlan_adaptor wlan_gen4m;do mkdir "$x/$n";git -C kernel/external/connectivity/$n archive HEAD |tar -xf - -C "$x/$n";done
fi
build(){ dir=$1;shift;log=logs/extra-${dir##*/}.log; if make -C kernel/vic O="$b" PYTHON=python3 -j2 M="$x/$dir" KERNEL_SRC="$PWD/kernel/vic" KERNEL_OUT="$b" "$@" modules >"$log" 2>&1;then echo "$dir OK";else echo "$dir failed";grep -iE 'error:|fatal error|No rule|undefined!' "$log" |head -3;tail -2 "$log";fi; }
cp drivers/yun_guard/policy.h "$x/yun_guard/"
build yun_guard
build yun_backlight
build gpu CONFIG_DRM_SCHED=m CONFIG_DRM_PANFROST=m
build common MTK_PLATFORM=mt6789 TARGET_BOARD_PLATFORM_WMT=mt6789
if test -f "$x/common/wmt_drv.ko";then
 build bt_mt66xx/wmt BT_PLATFORM=connac1x MODULE_ROOT="$x/bt_mt66xx/wmt" WMT_SRC_FOLDER="$x/common" KBUILD_EXTRA_SYMBOLS="$x/common/Module.symvers"
 export KCFLAGS="$KCFLAGS -I$x/common/common_main/include -I$x/common/common_main/linux/include -I$x/common/debug_utility -I$x/wlan_adaptor/include"
 build wlan_adaptor ADAPTOR_MODULE_NAME=wmt_chrdev_wifi DRIVER_ROOT="$x/wlan_adaptor" KBUILD_EXTRA_SYMBOLS="$x/common/Module.symvers"
 if test -f "$x/wlan_adaptor/wmt_chrdev_wifi.ko";then
 build wlan_gen4m DRIVER_ROOT="$x/wlan_gen4m" CONFIG_MTK_COMBO_WIFI_HIF=axi MODULE_NAME=wlan_drv_gen4m_6789 MTK_COMBO_CHIP=SOC2_1X1 WLAN_CHIP_ID=6789 MTK_ANDROID_WMT=y MTK_WLAN_SERVICE=yes WIFI_IP_SET=1 MTK_ANDROID_EMI=y KBUILD_EXTRA_SYMBOLS="$x/common/Module.symvers $x/wlan_adaptor/Module.symvers"
 fi
fi
find "$x" -name '*.ko' -printf '%f\n'
