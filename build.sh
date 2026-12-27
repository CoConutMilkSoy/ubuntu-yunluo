#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail
cd -- "$(dirname -- "$0")"
umask 022
case "${1:-}" in
    prepare|dtbs|kernel|boot|test|all|ubuntu|ubuntu-test|ubuntu-dev|ubuntu-install) ;;
    *) echo "Usage: ./build.sh prepare|dtbs|kernel|boot|test|all|ubuntu|ubuntu-test|ubuntu-dev|ubuntu-install" >&2; exit 2 ;;
esac
[[ $# == 1 ]] || exit 2
jobs=${JOBS:-3}
[[ $jobs =~ ^[1-9][0-9]*$ ]] || { echo 'Invalid JOBS' >&2; exit 2; }
out="$PWD/build/mainline"
src="$PWD/kernel/linux-7.4"
dtb=mt6789-xiaomi-yunluo.dtb
mkdir -p "$out"
exec 9>"$out/.build.lock"
flock -n 9 || { echo 'Mainline build already running' >&2; exit 1; }
profile=()
pack_options=()
config="$PWD/mainline/yunluo_defconfig"
unset YUNLUO_TEST_PROFILE YUNLUO_DEVELOPMENT YUNLUO_INSTALLED
if [[ $1 == ubuntu || $1 == ubuntu-test || $1 == ubuntu-dev || $1 == ubuntu-install ]]; then
    profile=(--ubuntu)
    export YUNLUO_TEST_PROFILE=ubuntu
    out="$out/ubuntu"
    mkdir -p "$out"
    dtb=mt6789-xiaomi-yunluo-ubuntu.dtb
    # simpledrm replaces simplefb, Ubuntu needs block and network support.
    sed -e '/^# CONFIG_BLOCK is not set$/d' -e '/^# CONFIG_NET is not set$/d' \
        -e '/^# CONFIG_MODULES is not set$/d' \
        -e '/^# CONFIG_WATCHDOG is not set$/d' \
        -e '/^CONFIG_FB_SIMPLE=y$/d' "$config" > "$out/merged.config"
    cat mainline/ubuntu/system.config >> "$out/merged.config"
    config="$out/merged.config"
    if [[ $1 == ubuntu-install ]]; then
        export YUNLUO_INSTALLED=1
        read -r revision <mainline/install/revision
        [[ $revision =~ ^[1-9][0-9]*$ ]] || exit 2
        profile+=(--installed)
        dtb=mt6789-xiaomi-yunluo-installed.dtb
        sed -i -e '/^# CONFIG_SWAP is not set$/d' -e '/^CONFIG_USB_MUSB_GADGET=y$/d' \
            -e '/^# CONFIG_RTC_HCTOSYS is not set$/d' \
            -e '/^CONFIG_MTK_PMIC_WRAP=m$/d' -e '/^CONFIG_MFD_MT6397=m$/d' \
            -e 's/^CONFIG_LOCALVERSION="-yunluo-mainline"$/CONFIG_LOCALVERSION="-yunluo-mainline-'"$revision"'"/' "$config"
        cat mainline/install/system.config >> "$config"
    fi
fi
obj="$out/linux"
images="$out/images"
if [[ $1 == ubuntu-install ]]; then
    images="$out/installed"
elif [[ $1 == ubuntu-dev ]]; then
    export YUNLUO_DEVELOPMENT=1
    images="$out/development"
    pack_options=(--development)
fi
mkdir -p "$obj" "$images"

export ARCH=arm64 LOCALVERSION= KBUILD_BUILD_USER=yunluo KBUILD_BUILD_HOST=mainline
export CROSS_COMPILE="$PWD/toolchains/gcc-15.3.0-nolibc/aarch64-linux/bin/aarch64-linux-"
export KBUILD_BUILD_VERSION=1 KBUILD_BUILD_TIMESTAMP='2026-12-20 00:00:00 UTC'
export GIT_CEILING_DIRECTORIES="$PWD/kernel:$PWD/build" LC_ALL=C
unset LLVM LLVM_IAS KCONFIG_CONFIG KCONFIG_ALLCONFIG
python3 mainline/prepare.py "${profile[@]}"
if [[ $1 == prepare ]]; then exit 0; fi
kmake=(make -s -C "$src" O="$obj" -j"$jobs")
"${kmake[@]}" KCONFIG_ALLCONFIG="$config" alldefconfig
# Check that Kconfig did not silently discard a requested dependency.
missing=$(grep -E '^(CONFIG_|# CONFIG_)' "$config" |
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
expected=7.4.0-yunluo-mainline
if [[ $1 == ubuntu-install ]]; then expected+="-$revision"; fi
[[ $release == "$expected" ]] || { echo "Unexpected release $release" >&2; exit 1; }
cmp "$obj/arch/arm64/kernel/yunluo.dtb" "$images/$dtb"
gzip -t "$obj/arch/arm64/boot/Image.gz"
cp "$obj/arch/arm64/boot/Image.gz" "$images/"
echo "Built $release with embedded $dtb"
if [[ $1 == kernel ]]; then exit 0; fi
"${CROSS_COMPILE}gcc" -nostdlib -static -s -Wl,--build-id=none \
    -I"$obj/arch/arm64/include/generated/uapi" -I"$src/arch/arm64/include/uapi" \
    -I"$src/include/uapi" -o "$out/reboot-bootloader" mainline/reboot-bootloader.S
if [[ ${YUNLUO_TEST_PROFILE:-} == ubuntu ]]; then
    "${kmake[@]}" modules
    "${kmake[@]}" headers
    "${CROSS_COMPILE}gcc" -Os -s -static -nostdlib -fno-stack-protector \
        -fno-asynchronous-unwind-tables -Wl,--build-id=none -Wall -Wextra -Werror \
        -isystem "$src/tools/include/nolibc" -isystem "$obj/usr/include" \
        -o "$out/ram-snapshot" mainline/ubuntu/ram-snapshot.c -lgcc
fi
if [[ $1 == ubuntu-dev || $1 == ubuntu-install ]]; then
    guard="$out/guard"
    mkdir -p "$guard"
    cp drivers/yun_guard/{Makefile,yun_guard.c,policy.h} "$guard/"
    "${kmake[@]}" M="$guard" KCFLAGS=-DYUNLUO_LVTS modules
    JOBS="$jobs" mainline/wifi/build.sh
    if [[ $1 == ubuntu-install ]]; then
        JOBS="$jobs" mainline/power/build.sh
        JOBS="$jobs" mainline/audio/build.sh
        motion="$out/motion"
        mkdir -p "$motion"
        cp mainline/motion/{Makefile,yunluo-bma4xy.c} "$motion/"
        "${kmake[@]}" M="$motion" modules
        mainline/camera/build.sh
    fi
fi
python3 mainline/pack.py "${profile[@]}" "${pack_options[@]}"
if [[ $1 == boot ]]; then exit 0; fi
(cd "$images" && sha256sum -c SHA256SUMS)
if [[ $1 == ubuntu ]]; then exit 0; fi
lib="$src/scripts/dtc/libfdt"
# Match the in-kernel implementation. The system lib supplies fdt_check_full.
cc -std=gnu11 -Wall -Wextra -Werror -I"$lib" -o "$out/handoff" \
    mainline/tests/handoff.c "$lib"/{fdt,fdt_ro,fdt_rw,fdt_wip,fdt_sw,fdt_strerror,fdt_addresses,fdt_empty_tree}.c \
    -l:libfdt.so.1
python3 mainline/tests/handoff.py
python3 mainline/tests/logstore.py
if [[ $1 == ubuntu-test || $1 == ubuntu-dev || $1 == ubuntu-install ]]; then
    cc -std=gnu11 -O2 -Wall -Wextra -Werror -o "$out/test-nt36523" mainline/tests/nt36523.c
    "$out/test-nt36523" runtime/firmware/novatek_nt36523_L83_fw0{1,2}.bin
    mainline/ubuntu/qemu-disk.sh
    if [[ $1 == ubuntu-install ]]; then
        python3 mainline/tests/installed.py
        python3 mainline/tests/typec/check.py
    else
        python3 mainline/tests/ubuntu.py
    fi
else
    python3 mainline/tests/boot.py
fi
