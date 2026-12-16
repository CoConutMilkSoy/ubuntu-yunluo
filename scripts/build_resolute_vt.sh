#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
root=$PWD
export PATH="$root/toolchains/clang-r416183b/bin:$PATH" ARCH=arm64 LLVM=1 LLVM_IAS=1 CROSS_COMPILE=aarch64-linux-gnu- KCFLAGS=-D__ANDROID_COMMON_KERNEL__
export KBUILD_BUILD_USER=yunluo KBUILD_BUILD_HOST=resolute-lab LOCALVERSION=-android12-9-gd92da041e3ad
b=$root/out/resolute-vt
mkdir -p "$b"
test -f "$b/.config" || cp out/noble-vt/.config "$b/.config"
for opt in USER_NS PID_NS SYSVIPC TMPFS_XATTR TMPFS_POSIX_ACL CGROUP_PIDS; do kernel/vic/scripts/config --file "$b/.config" -e "$opt"; done
run() { make -C "$root/kernel/vic" O="$b" PYTHON=python3 -j2 "$@"; }
run olddefconfig
diff -u out/noble-vt/.config "$b/.config" > logs/resolute-vt-config.diff || test $? = 1
for opt in USER_NS PID_NS SYSVIPC TMPFS_XATTR TMPFS_POSIX_ACL CGROUP_PIDS VT MODVERSIONS; do grep -x "CONFIG_$opt=y" "$b/.config"; done
run Image.gz
gzip -t "$b/arch/arm64/boot/Image.gz"
