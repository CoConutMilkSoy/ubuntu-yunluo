#!/bin/sh
set -eu
cd /usr/local/lib/yunluo/radio
[ "$(uname -r)" = 5.10.243-android12-9-gd92da041e3ad ]
sha256sum -c SHA256SUMS >/dev/null
for f in firmware/*; do cmp -s "$f" "/vendor/$f" || exit 1; done
[ -d /sys/module/cfg80211 ]
load() { if [ ! -d "/sys/module/$1" ]; then /usr/sbin/insmod "./$1.ko"; fi; }
for m in btif_drv connadp wmt_drv; do load "$m"; done
if [ ! -c /dev/stpwmt ]; then
 if [ ! -L /sys/bus/platform/devices/18002000.consys/driver ]; then python3 -I wmt_loader.py; fi
 python3 -I wmt_common_init.py
fi
[ -c /dev/stpwmt ]
for m in wmt_chrdev_wifi wlan_drv_gen4m_6789 bt_drv_connac1x; do load "$m"; done
[ -c /dev/stpbt ] && [ -c /dev/wmtWifi ] || exit 1
exec python3 -I -u wmt_launcher.py
