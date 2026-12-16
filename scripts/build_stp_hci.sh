#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
export PATH="$PWD/toolchains/clang-r416183b/bin:$PATH" ARCH=arm64 LLVM=1 LLVM_IAS=1 CROSS_COMPILE=aarch64-linux-gnu- KCFLAGS=-D__ANDROID_COMMON_KERNEL__ LOCALVERSION=-android12-9-gd92da041e3ad
make -C kernel/vic O="$PWD/out/noble-min" PYTHON=python3 -j2 M="$PWD/drivers/yun_stp_hci" KBUILD_EXTRA_SYMBOLS="$PWD/out/noble-min/vmlinux.symvers $PWD/extracted/gpu/wmt_vendor.symvers" modules
