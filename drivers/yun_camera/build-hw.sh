#!/usr/bin/env bash
# Standalone bring-up only. Never install test modules automatically.
set -euo pipefail
cd "$(dirname "$0")/../.."
root=$PWD
out="$root/build/${BUILD_PROFILE:-yunluo}"
b="$out/kernel"
src="$root/kernel/vic"
export PATH="${CLANG_DIR:-$root/toolchains/clang-r416183b}/bin:$PATH"
export ARCH=arm64 LLVM=1 LLVM_IAS=1 CROSS_COMPILE=aarch64-linux-gnu-
export KCFLAGS=-D__ANDROID_COMMON_KERNEL__ LOCALVERSION="-yunluo-${YUNLUO_REVISION:-1}"
export GIT_CEILING_DIRECTORIES="$root/kernel:$root/build"
release=$(cat "$b/include/config/kernel.release")
[[ $release == "5.10.243$LOCALVERSION" && -s $b/Module.symvers ]]
work=$(mktemp -d "$out/camera.XXXXXXXX")
mkdir "$work"/{dip,bridge,package}
cp "$src"/drivers/misc/mediatek/cameraisp/dip/isp_6s/{Makefile,camera_dip.c,camera_dip.h} "$work/dip"
patch --batch --fuzz=0 -p1 -d "$work/dip" <patches/kernel-dip-mt6789.diff
cp drivers/yun_camera/{Makefile,yun_camera.c} "$work/bridge/"
cp -r "$src"/drivers/misc/mediatek/lens/vcm/proprietary/main "$work/mainaf"
patch --batch --fuzz=0 -p1 -d "$work/mainaf" <patches/kernel-mainaf-yunluo.diff
for name in dip bridge mainaf; do
 make -s -C "$src" O="$b" M="$work/$name" modules
done
pkg="$work/package"
install_module() {
 [[ $(modinfo -F vermagic "$1") == "$release "* ]]
 llvm-strip --strip-debug "$1" -o "$pkg/${1##*/}"
}
for name in imgsensor_isp6s archcounter_timesync cam_qos camera_isp gz_trusty_mod gz_ipc_mod gz_tz_system iommu_gz trusted_mem mtk_sec_heap camera_mem cmdq-sec-drv mdp_drv_mt6789; do
 mapfile -t matches < <(find "$b" -name "$name.ko")
 [[ ${#matches[@]} == 1 ]]
 install_module "${matches[0]}"
done
install_module "$work/dip/camera_dip_isp6s.ko"
install_module "$work/mainaf/mainaf.ko"
install_module "$work/bridge/yun_camera.ko"
cp drivers/yun_camera/{worker,check-*}.py packaging/camera/{tuning.json,p2.json,job0.bin,job1.bin} "$pkg/"
printf '%s\n' "$release" > "$pkg/kernel.release"
(cd "$pkg" && sha256sum *.ko *.py job?.bin tuning.json p2.json kernel.release >SHA256SUMS)
echo "$pkg"
