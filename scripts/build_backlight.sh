#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
export PATH="$PWD/toolchains/clang-r416183b/bin:$PATH" ARCH=arm64 LLVM=1 LLVM_IAS=1 CROSS_COMPILE=aarch64-linux-gnu- KCFLAGS=-D__ANDROID_COMMON_KERNEL__ LOCALVERSION=-android12-9-gd92da041e3ad
make -C kernel/vic O="$PWD/out/noble-vt" PYTHON=python3 -j2 modules_prepare
make -C kernel/vic O="$PWD/out/noble-vt" PYTHON=python3 -j2 M="$PWD/drivers/yun_backlight" KBUILD_EXTRA_SYMBOLS="$PWD/out/noble-vt/vmlinux.symvers" modules
llvm-strip --strip-debug drivers/yun_backlight/yun_backlight.ko -o out/yun_backlight.ko
