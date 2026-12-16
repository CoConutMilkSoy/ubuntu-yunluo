#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
m=$PWD/out/gauge
s=$PWD/kernel/vic/drivers/power/supply
cp "$s"/mtk_battery*.c "$s"/mt6358-gauge.c "$m/"
sed -i '/^bool is_daemon_support(/,/^}/s/bool is_support = true;/bool is_support = false;/' "$m/mtk_battery_daemon.c"
diff -u "$s/mtk_battery_daemon.c" "$m/mtk_battery_daemon.c" > patches/kernel-gauge.diff || test $? = 1
head -5 "$s/Makefile" > "$m/Makefile"
echo 'ccflags-y += -I$(srctree)/drivers/power/supply' >> "$m/Makefile"
sed -n '95,96p' "$s/Makefile" >> "$m/Makefile"
export PATH="$PWD/toolchains/clang-r416183b/bin:$PATH" ARCH=arm64 LLVM=1 LLVM_IAS=1 CROSS_COMPILE=aarch64-linux-gnu- KCFLAGS=-D__ANDROID_COMMON_KERNEL__ LOCALVERSION=-android12-9-gd92da041e3ad
make -C kernel/vic O="$PWD/out/vic" PYTHON=python3 -j2 modules_prepare
python3 - <<'PY'
from pathlib import Path
import subprocess
with open('out/gauge/vendor.symvers','w') as f:
 for m in Path('out/console-root/yun/mod').glob('*.ko'):
  if m.name=='mt6358_battery.ko':continue
  for l in subprocess.run(['modprobe','--show-exports',str(m.resolve())],capture_output=True,text=True).stdout.splitlines():
   crc,sym=l.split();print(crc,sym,m.stem,'EXPORT_SYMBOL','',sep='\t',file=f)
PY
make -C kernel/vic O="$PWD/out/vic" PYTHON=python3 -j2 M="$m" KBUILD_EXTRA_SYMBOLS="$PWD/out/vic/vmlinux.symvers $m/vendor.symvers" modules
