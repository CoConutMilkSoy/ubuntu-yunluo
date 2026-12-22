#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail
cd -- "$(dirname -- "$0")"
umask 022
case "${1:-}" in
    prepare|dtbs|kernel|boot|test|all) ;;
    *) echo "Usage: ./build.sh prepare|dtbs|kernel|boot|test|all" >&2; exit 2 ;;
esac
[[ $# == 1 ]] || exit 2
jobs=${JOBS:-3}
[[ $jobs =~ ^[1-9][0-9]*$ ]] || { echo 'Invalid JOBS' >&2; exit 2; }
out="$PWD/build/mainline"
src="$PWD/kernel/linux-7.4"
obj="$out/linux"
images="$out/images"
dtb=mt6789-xiaomi-yunluo.dtb
mkdir -p "$obj" "$images"
exec 9>"$out/.build.lock"
flock -n 9 || { echo 'Mainline build already running' >&2; exit 1; }

export ARCH=arm64 LOCALVERSION= KBUILD_BUILD_USER=yunluo KBUILD_BUILD_HOST=mainline
export CROSS_COMPILE="$PWD/toolchains/gcc-15.3.0-nolibc/aarch64-linux/bin/aarch64-linux-"
export KBUILD_BUILD_VERSION=1 KBUILD_BUILD_TIMESTAMP='2026-12-20 00:00:00 UTC'
export GIT_CEILING_DIRECTORIES="$PWD/kernel:$PWD/build" LC_ALL=C
unset LLVM LLVM_IAS KCONFIG_CONFIG KCONFIG_ALLCONFIG
python3 mainline/prepare.py
if [[ $1 == prepare ]]; then exit 0; fi
kmake=(make -s -C "$src" O="$obj" -j"$jobs")
"${kmake[@]}" KCONFIG_ALLCONFIG="$PWD/mainline/yunluo_defconfig" alldefconfig
# Check that Kconfig did not silently discard a requested dependency.
missing=$(grep -E '^(CONFIG_|# CONFIG_)' mainline/yunluo_defconfig |
          grep -Fxv -f "$obj/.config" || true)
if [[ -n $missing ]]; then
    printf 'Unexpected Kconfig result:\n%s\n' "$missing" >&2
    exit 1
fi
"${kmake[@]}" W=1 "mediatek/$dtb"
cp "$obj/arch/arm64/boot/dts/mediatek/$dtb" "$images/$dtb"
if [[ $1 == dtbs ]]; then exit 0; fi
"${kmake[@]}" Image.gz
release=$(cat "$obj/include/config/kernel.release")
[[ $release == 7.4.0-yunluo-mainline ]] || { echo "Unexpected release $release" >&2; exit 1; }
cmp "$obj/arch/arm64/kernel/yunluo.dtb" "$images/$dtb"
gzip -t "$obj/arch/arm64/boot/Image.gz"
cp "$obj/arch/arm64/boot/Image.gz" "$images/"
echo "Built $release with embedded $dtb"
if [[ $1 == kernel ]]; then exit 0; fi
"${CROSS_COMPILE}gcc" -nostdlib -static -s -Wl,--build-id=none \
    -I"$obj/arch/arm64/include/generated/uapi" -I"$src/arch/arm64/include/uapi" \
    -I"$src/include/uapi" -o "$out/reboot-bootloader" mainline/reboot-bootloader.S
python3 mainline/pack.py
if [[ $1 == boot ]]; then exit 0; fi
(cd "$images" && sha256sum -c SHA256SUMS)
lib="$src/scripts/dtc/libfdt"
# Match the in-kernel implementation. The system lib supplies fdt_check_full.
cc -std=gnu11 -Wall -Wextra -Werror -I"$lib" -o "$out/handoff" \
    mainline/tests/handoff.c "$lib"/{fdt,fdt_ro,fdt_rw,fdt_wip,fdt_sw,fdt_strerror,fdt_addresses,fdt_empty_tree}.c \
    -l:libfdt.so.1
python3 mainline/tests/handoff.py
python3 mainline/tests/logstore.py
python3 mainline/tests/boot.py
