#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Import only the MT6366 files used by the 5.10 image, then apply its fixes
# before the Linux 7.4 API changes. The downstream kernel tree is never edited.
set -euo pipefail
cd "$(dirname "$0")/../.."
x="$PWD/build/mainline/power"
b="$PWD/build/mainline/ubuntu/linux"
rev=d92da041e3ad824c273877abeeeb07c145c37d02
mkdir -p "$x"
cc -std=c11 -Wall -Wextra -Werror mainline/tests/charge.c -o "$x/test-charge"
"$x/test-charge"
cc -std=c11 -Wall -Wextra -Werror mainline/tests/typec.c -o "$x/test-typec"
"$x/test-typec"
while read -r hash file; do
    if [[ -f kernel/vic/drivers/power/supply/$file ]]; then
        cp "kernel/vic/drivers/power/supply/$file" "$x/$file"
    else
        curl -fLsS --retry 3 -o "$x/$file" \
            "https://raw.githubusercontent.com/damnms/kernel_xiaomi-yunluo/$rev/drivers/power/supply/$file"
    fi
done <mainline/power/SHA256SUMS
(cd "$x" && sha256sum --quiet -c "$OLDPWD/mainline/power/SHA256SUMS")
patch -s --batch --fuzz=0 "$x/mtk_battery_daemon.c" <patches/kernel-gauge.diff
for patch in bms gauge-capacity gauge-display; do
    patch -s --batch --fuzz=0 "$x/mtk_battery.c" <"patches/kernel-$patch.diff"
done
patch -s --batch --fuzz=0 "$x/mtk_battery_algo.c" <patches/kernel-gauge-eoc.diff
patch -s --batch --fuzz=0 -p1 -d "$x" <mainline/power/linux74.patch
patch -s --batch --fuzz=0 -p1 -d "$x" <mainline/power/charge-gauge.patch
python3 mainline/tests/gauge-ui.py "$x/mtk_battery_algo.c"
cp mainline/power/Makefile "$x/"
make -s -j"${JOBS:-3}" -C kernel/linux-7.4 O="$b" M="$x" modules
