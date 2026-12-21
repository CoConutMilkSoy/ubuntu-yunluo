#!/usr/bin/env bash
set -euo pipefail
cd "$ROOT"
b=$OUT/kernel
x=$(mktemp -d "$OUT/extra.XXXXXX")
for n in yun_guard yun_backlight yun_otg yun_motion; do mkdir "$x/$n";cp drivers/$n/Makefile drivers/$n/$n.c "$x/$n/";done
cp drivers/yun_guard/policy.h "$x/yun_guard/"
mkdir "$x/gpu";cp -r drivers/panfrost/* "$x/gpu/"
mkdir "$x/gauge";cp packaging/gauge/Makefile kernel/vic/drivers/power/supply/{mtk_battery*,mt6358-gauge}.c "$x/gauge/"
patch --batch --fuzz=0 "$x/gauge/mtk_battery_daemon.c" <patches/kernel-gauge.diff
patch --batch --fuzz=0 "$x/gauge/mtk_battery.c" <patches/kernel-bms.diff
patch --batch --fuzz=0 "$x/gauge/mtk_battery.c" <patches/kernel-gauge-capacity.diff
patch --batch --fuzz=0 "$x/gauge/mtk_battery.c" <patches/kernel-gauge-display.diff
patch --batch --fuzz=0 "$x/gauge/mtk_battery_algo.c" <patches/kernel-gauge-eoc.diff
while read -r n rev; do [[ $(git -C "kernel/external/connectivity/$n" rev-parse HEAD) == "$rev" ]] || { echo "Source mismatch: $n";exit 1; };mkdir "$x/$n";git -C "kernel/external/connectivity/$n" archive HEAD|tar -xf - -C "$x/$n";done <packaging/connectivity.lock
build(){ make -C "$KERNEL_SRC" O="$b" PYTHON=python3 -j"$JOBS" M="$x/$1" KERNEL_SRC="$KERNEL_SRC" KERNEL_OUT="$b" "${@:2}" modules; }
build gauge
build yun_guard
build yun_backlight
build yun_otg
build yun_motion
mkdir "$x/codec"
cp "$KERNEL_SRC"/sound/soc/codecs/{mt6358.c,mt6358.h,mt6358-accdet.h} "$x/codec/"
printf '%s\n' 'obj-m += snd-soc-mt6366.o' 'snd-soc-mt6366-objs := mt6358.o' 'ccflags-y += -I$(srctree)/drivers/misc/mediatek/scp/include -I$(srctree)/sound/soc/mediatek/common' >"$x/codec/Makefile"
patch --batch --fuzz=0 -p1 -d "$x/codec" <patches/kernel-mt6366-mic.diff
build codec
mkdir "$x"/{yun_camera,dip}
cp drivers/yun_camera/{Makefile,yun_camera.c} "$x/yun_camera/"
cp "$KERNEL_SRC"/drivers/misc/mediatek/cameraisp/dip/isp_6s/{Makefile,camera_dip.c,camera_dip.h} "$x/dip/"
patch --batch --fuzz=0 -p1 -d "$x/dip" <patches/kernel-dip-mt6789.diff
build dip
cp -r "$KERNEL_SRC"/drivers/misc/mediatek/lens/vcm/proprietary/main "$x/mainaf"
patch --batch --fuzz=0 -p1 -d "$x/mainaf" <patches/kernel-mainaf-yunluo.diff
build mainaf
build yun_camera
mkdir "$x/nt36523"
cp "$KERNEL_SRC"/drivers/input/touchscreen/nt36523/{Makefile,*.c,*.h} "$x/nt36523/"
echo 'ccflags-y += -I$(srctree)/drivers/input/touchscreen/nt36523' >> "$x/nt36523/Makefile"
patch --batch --fuzz=0 -d "$x/nt36523" -p1 <patches/kernel-nt36523-startup.diff
build nt36523
build gpu CONFIG_DRM_SCHED=m CONFIG_DRM_PANFROST=m
build common MTK_PLATFORM=mt6789 TARGET_BOARD_PLATFORM_WMT=mt6789
build bt_mt66xx/wmt BT_PLATFORM=connac1x MODULE_ROOT="$x/bt_mt66xx/wmt" WMT_SRC_FOLDER="$x/common" KBUILD_EXTRA_SYMBOLS="$x/common/Module.symvers"
export KCFLAGS="$KCFLAGS -I$x/common/common_main/include -I$x/common/common_main/linux/include -I$x/common/debug_utility -I$x/wlan_adaptor/include"
build wlan_adaptor ADAPTOR_MODULE_NAME=wmt_chrdev_wifi DRIVER_ROOT="$x/wlan_adaptor" KBUILD_EXTRA_SYMBOLS="$x/common/Module.symvers"
build wlan_gen4m DRIVER_ROOT="$x/wlan_gen4m" CONFIG_MTK_COMBO_WIFI_HIF=axi MODULE_NAME=wlan_drv_gen4m_6789 MTK_COMBO_CHIP=SOC2_1X1 WLAN_CHIP_ID=6789 MTK_ANDROID_WMT=y MTK_WLAN_SERVICE=yes WIFI_IP_SET=1 MTK_ANDROID_EMI=y KBUILD_EXTRA_SYMBOLS="$x/common/Module.symvers $x/wlan_adaptor/Module.symvers"

find "$x" -name '*.ko'|sort >"$OUT/drivers.list"
test "$(wc -l <"$OUT/drivers.list")" = 16
