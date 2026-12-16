#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
root=$PWD
export PATH="$root/toolchains/clang-r416183b/bin:$PATH"
export ARCH=arm64 LLVM=1 LLVM_IAS=1 CROSS_COMPILE=aarch64-linux-gnu- KCFLAGS=-D__ANDROID_COMMON_KERNEL__
export KBUILD_BUILD_USER=yunluo KBUILD_BUILD_HOST=noble-lab
export LOCALVERSION=-android12-9-gd92da041e3ad
b=$root/out/noble-min
mkdir -p "$b"
test -f "$b/.config" || cp configs/noble-min.config "$b/.config"
run() { make -C "$root/kernel/vic" O="$b" PYTHON=python3 -j2 "$@"; }
clang --version
run olddefconfig
diff -u configs/lineage.config "$b/.config" > logs/noble-min-config.diff || test $? = 1
run prepare
cat "$b/include/config/kernel.release"
run Image.gz
