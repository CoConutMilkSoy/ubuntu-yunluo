#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$0")"
case "${1:-}" in kernel|drivers|base|boot|rootfs|all) ;; *) echo 'Usage: ./build.sh kernel|drivers|base|boot|rootfs|all' >&2; exit 2;; esac
[[ $# == 1 ]] || exit 2
if [[ $1 == base ]]; then exec bash scripts/image/qemu-base.sh; fi
if [[ $1 == all || $1 == rootfs ]];then
 for tool in openssl systemctl fakeroot zstd mke2fs e2fsck blkid debugfs depmod; do
  command -v "$tool" >/dev/null || { echo "Missing build dependency: $tool" >&2; exit 1; }
 done
 python3 scripts/image/base.py check
fi
umask 022
profile=${BUILD_PROFILE:-yunluo}
[[ $profile =~ ^[a-zA-Z0-9_-]+$ ]] || exit 2
export ROOT=$PWD OUT=$PWD/build/$profile
# Keep the enclosing project revision out of Kbuild kernelrelease.
export GIT_CEILING_DIRECTORIES="$PWD/kernel:$PWD/build"
revision=${YUNLUO_REVISION:-1}
[[ $revision =~ ^[1-9][0-9]{0,8}$ ]] || { echo 'Invalid YUNLUO_REVISION' >&2; exit 2; }
export LOCALVERSION="-yunluo-$revision" KERNEL_RELEASE="5.10.243-yunluo-$revision"
export PATH="${CLANG_DIR:-$PWD/toolchains/clang-r416183b}/bin:$PATH" ARCH=arm64 LLVM=1 LLVM_IAS=1 CROSS_COMPILE=aarch64-linux-gnu- KCFLAGS=-D__ANDROID_COMMON_KERNEL__ KBUILD_BUILD_USER=yunluo KBUILD_BUILD_HOST=resolute-lab
export JOBS=${JOBS:-2} KERNEL_SRC=$PWD/kernel/vic
[[ $JOBS =~ ^[1-9][0-9]*$ && -f $KERNEL_SRC/Makefile && -x ${CLANG_DIR:-$PWD/toolchains/clang-r416183b}/bin/clang ]] || { echo 'Check JOBS, kernel/vic and CLANG_DIR (README.md)' >&2; exit 1; }
b=$OUT/kernel; mkdir -p "$b" "$OUT/images" "$OUT/logs"
exec 9>"$OUT/.build.lock"; flock -n 9 || { echo 'Build in progress' >&2;exit 1; }
if [[ $1 == boot || $1 == rootfs ]]; then
 if [[ $1 == boot && -z ${ROOT_UUID:-} ]]; then
  echo 'Set ROOT_UUID to the UUID of the installed root filesystem' >&2
  exit 1
 fi
 for input in kernel/arch/arm64/boot/Image.gz kernel/include/config/kernel.release kernel/vmlinux.symvers kernel/Module.symvers kernel/modules.builtin kernel/modules.builtin.modinfo images/Image.gz drivers.list; do
  [[ -s $OUT/$input ]] || { echo "Missing $input; run ./build.sh drivers first" >&2; exit 1; }
 done
 cmp "$b/arch/arm64/boot/Image.gz" "$OUT/images/Image.gz"
 gzip -t "$OUT/images/Image.gz"
 echo 'Reusing kernel and compiled modules (no make)'
 exec python3 scripts/image/assemble.py "$1"
fi
if ! cmp -s configs/resolute-vt.config "$b/.config";then cp configs/resolute-vt.config "$b/.config";fi
make -C "$KERNEL_SRC" O="$b" -j"$JOBS" PYTHON=python3 olddefconfig
make -C "$KERNEL_SRC" O="$b" -j"$JOBS" PYTHON=python3 Image.gz
gzip -t "$b/arch/arm64/boot/Image.gz"
[[ $(cat "$b/include/config/kernel.release") == "$KERNEL_RELEASE" ]] || { echo 'Unexpected kernel release; use the pinned source archive without .git' >&2;exit 1; }
cp "$b/arch/arm64/boot/Image.gz" "$OUT/images/Image.gz"
if [[ $1 != kernel ]]; then
 make -C "$KERNEL_SRC" O="$b" -j"$JOBS" PYTHON=python3 modules
 bash scripts/image/modules.sh
 python3 scripts/image/assemble.py "$1"
fi
