#!/bin/sh
set -eu
/usr/local/lib/yunluo/radio/wait.sh panel
for m in xiaomi_touch nt36523_touch; do
 if [ ! -d "/sys/module/$m" ]; then /usr/sbin/insmod "/lib/modules/$(uname -r)/extra/$m.ko"; fi
done
for n in $(seq 1 40); do
 for e in /sys/class/input/event*/device/name; do
  if grep -qx NVTCapacitiveTouchScreen "$e"; then exit 0; fi
 done
 sleep .25
done
exit 1
