#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
root=$PWD
export PATH="$root/toolchains/clang-r416183b/bin:$PATH" ARCH=arm64 LLVM=1 LLVM_IAS=1 CROSS_COMPILE=aarch64-linux-gnu- KCFLAGS=-D__ANDROID_COMMON_KERNEL__
export KBUILD_BUILD_USER=yunluo KBUILD_BUILD_HOST=resolute-lab LOCALVERSION=-android12-9-gd92da041e3ad
python3 scripts/resolute_abi.py noble-vt resolute-vt
for g in a b c d;do
 case "$g" in a) opts='TMPFS_XATTR TMPFS_POSIX_ACL';; b) opts=CGROUP_PIDS;; c) opts='USER_NS PID_NS';; d) opts='SYSVIPC IPC_NS';; esac
 n=resolute-$g; b=$root/out/$n; mkdir "$b"; cp out/noble-vt/.config "$b/.config"
 for o in $opts;do kernel/vic/scripts/config --file "$b/.config" -e "$o";done
 log=logs/$n-build.log; echo "starting $n $opts"
 make -C kernel/vic O="$b" PYTHON=python3 -j2 olddefconfig >"$log" 2>&1
 diff -u out/noble-vt/.config "$b/.config" >logs/$n-config.diff || test $? = 1
 for o in $opts MODVERSIONS VT; do grep -qx "CONFIG_$o=y" "$b/.config";done
 if make -C kernel/vic O="$b" PYTHON=python3 -j2 Image.gz >>"$log" 2>&1;then
 gzip -t "$b/arch/arm64/boot/Image.gz"; python3 scripts/resolute_abi.py "$n"
 else tail -6 "$log";fi
done
sha256sum -c logs/vt-images.sha256
