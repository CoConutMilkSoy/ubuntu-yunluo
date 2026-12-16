#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
export PATH="$PWD/toolchains/clang-r416183b/bin:$PATH" ARCH=arm64 LLVM=1 LLVM_IAS=1 CROSS_COMPILE=aarch64-linux-gnu- KCFLAGS=-D__ANDROID_COMMON_KERNEL__ LOCALVERSION=-android12-9-gd92da041e3ad
make -C kernel/vic O="$PWD/out/vic" PYTHON=python3 -j2 M="$PWD/drivers/yun_guard" KBUILD_EXTRA_SYMBOLS="$PWD/out/vic/vmlinux.symvers" modules
llvm-strip --strip-debug drivers/yun_guard/yun_guard.ko -o out/yun_guard.ko
