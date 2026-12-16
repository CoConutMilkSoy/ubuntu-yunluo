#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
export PATH="$PWD/toolchains/clang-r416183b/bin:$PATH" ARCH=arm64 LLVM=1 LLVM_IAS=1 CROSS_COMPILE=aarch64-linux-gnu- KCFLAGS=-D__ANDROID_COMMON_KERNEL__ LOCALVERSION=-android12-9-gd92da041e3ad
b=$PWD/out/noble-min
make -C kernel/vic O="$b" PYTHON=python3 -j2 modules_prepare
make -C kernel/vic O="$b" PYTHON=python3 -j2 M="$PWD/out/panfrost-mt6789" CONFIG_DRM_SCHED=m CONFIG_DRM_PANFROST=m KBUILD_EXTRA_SYMBOLS="$b/vmlinux.symvers $PWD/out/panfrost-mt6789/vendor.symvers" modules
