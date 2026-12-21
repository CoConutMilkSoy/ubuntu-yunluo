#!/bin/sh
set -eu
cd /usr/local/lib/yunluo/radio
sha256sum -c SHA256SUMS >/dev/null
/usr/sbin/modprobe -a cfg80211 mac80211 btif_drv connadp wmt_drv
if [ ! -c /dev/stpwmt ]; then
 if [ ! -L /sys/bus/platform/devices/18002000.consys/driver ]; then python3 -I wmt_loader.py; fi
 python3 -I wmt_common_init.py
fi
[ -c /dev/stpwmt ]
/usr/sbin/modprobe -a wmt_chrdev_wifi wlan_drv_gen4m_6789 bt_drv_connac1x
[ -c /dev/stpbt ] && [ -c /dev/wmtWifi ] || exit 1
exec python3 -I -u wmt_launcher.py
