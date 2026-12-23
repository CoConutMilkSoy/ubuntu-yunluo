#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
cd "$(dirname "$0")/../.."
out=$PWD/build/mainline/ubuntu/camera
mkdir -p "$out"
python3 mainline/camera/tables.py >"$out/tables.h"
cp mainline/camera/{Makefile,*.c} "$out/"
sed '/\.wait_prepare = vb2_ops_wait_prepare/d;s/, .llseek = no_llseek,/,/' drivers/yun_camera/yun_camera.c >"$out/yun_camera.c"
make -s -C kernel/linux-7.4 O="$PWD/build/mainline/ubuntu/linux" M="$out" -j3 modules
cp drivers/yun_camera/worker.py "$out/worker.py"
patch -s --batch --fuzz=0 "$out/worker.py" <mainline/camera/worker.patch
python3 -m py_compile "$out/worker.py"
