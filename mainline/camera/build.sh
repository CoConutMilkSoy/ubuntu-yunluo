#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail
cd "$(dirname "$0")/../.."
u="$PWD/build/mainline/ubuntu"
b="$u/camera"
sysroot="$b/sysroot"
lib="$sysroot/usr/lib/aarch64-linux-gnu"
cc="$PWD/toolchains/gcc-15.3.0-nolibc/aarch64-linux/bin/aarch64-linux-gcc"
python3 -B mainline/camera/sysroot.py
test -s "$b/iq-fields.h" && test -s "$b/iq-slopes.h"
flags=(--sysroot="$sysroot" -std=gnu17 -O2 -Wall -Wextra -Werror -ffp-contract=off -fPIE -pie
       -fstack-protector-strong -D_FORTIFY_SOURCE=2
       -isystem "$sysroot/usr/include/aarch64-linux-gnu" -isystem "$sysroot/usr/include"
       -isystem "$u/linux/usr/include" -I"$b" -B"$lib/" -L"$lib" -Wl,-rpath-link,"$lib"
       -Wl,--dynamic-linker=/lib/ld-linux-aarch64.so.1 -Wl,-z,relro,-z,now)
libs=(-l:libjansson.so.4 -l:libcrypto.so.3 -l:libm.so.6)
src=mainline/camera/redmiaiq
common=("$src"/{iq,algorithms,color,lsc,focus}.c)
"$cc" "${flags[@]}" -o "$b/redmiaiq" "${common[@]}" "$src"/{v4l2,service}.c "${libs[@]}"
"$cc" "${flags[@]}" -o "$b/test-redmiaiq" "${common[@]}" mainline/tests/redmiaiq.c "${libs[@]}"
qemu-aarch64 -L "$sysroot" "$b/redmiaiq" --check --defaults "$b/iqfiles" --iq-dir "$b/iqfiles"
for sensor in gc08a3 hi846; do
    qemu-aarch64 -L "$sysroot" "$b/test-redmiaiq" "$sensor" "$b/iqfiles/$sensor.json"
done
