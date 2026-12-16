#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$0")"
case "${1:-}" in kernel|drivers|all) ;; *) echo 'Usage: ./build.sh kernel|drivers|all' >&2; exit 2;; esac
[[ $# == 1 ]] || exit 2
if [[ $1 == all && $EUID != 0 ]];then
 echo 'all requires a privileged, isolated Linux build VM with ARM64 binfmt (see README.md)' >&2;exit 1
fi
umask 022
export ROOT=$PWD OUT=$PWD/build/yunluo
# Keep the enclosing project revision out of Kbuild kernelrelease.
export GIT_CEILING_DIRECTORIES="$PWD/kernel:$PWD/build"
export PATH="${CLANG_DIR:-$PWD/toolchains/clang-r416183b}/bin:$PATH" ARCH=arm64 LLVM=1 LLVM_IAS=1 CROSS_COMPILE=aarch64-linux-gnu- KCFLAGS=-D__ANDROID_COMMON_KERNEL__ LOCALVERSION=-android12-9-gd92da041e3ad KBUILD_BUILD_USER=yunluo KBUILD_BUILD_HOST=resolute-lab
export JOBS=${JOBS:-2} KERNEL_SRC=$PWD/kernel/vic
[[ $JOBS =~ ^[1-9][0-9]*$ && -f $KERNEL_SRC/Makefile && -x ${CLANG_DIR:-$PWD/toolchains/clang-r416183b}/bin/clang ]] || { echo 'Check JOBS, kernel/vic and CLANG_DIR (README.md)' >&2; exit 1; }
b=$OUT/kernel; mkdir -p "$b" "$OUT/images" "$OUT/logs"
exec 9>"$OUT/.build.lock"; flock -n 9 || { echo 'Build in progress' >&2;exit 1; }
if ! cmp -s configs/resolute-vt.config "$b/.config";then cp configs/resolute-vt.config "$b/.config";fi
make -C "$KERNEL_SRC" O="$b" -j"$JOBS" PYTHON=python3 olddefconfig
make -C "$KERNEL_SRC" O="$b" -j"$JOBS" PYTHON=python3 Image.gz
gzip -t "$b/arch/arm64/boot/Image.gz"
[[ $(cat "$b/include/config/kernel.release") == 5.10.243-android12-9-gd92da041e3ad ]] || { echo 'Unexpected kernel release; use the pinned source archive without .git' >&2;exit 1; }
cp "$b/arch/arm64/boot/Image.gz" "$OUT/images/Image.gz"
if [[ $1 != kernel ]]; then
 make -C "$KERNEL_SRC" O="$b" -j"$JOBS" PYTHON=python3 modules
 bash scripts/image/modules.sh
 python3 scripts/image/assemble.py "$1"
fi
