#!/bin/sh
set -eu

panel=/sys/class/drm/card0-DSI-1/enabled
for n in $(seq 1 300); do
    if [ -r "$panel" ] && grep -qx enabled "$panel"; then
        break
    fi
    sleep 0.1
done
grep -qx enabled "$panel" || exit 1
# Allow the panel reset sequence to finish before probing the shared controller.
sleep 0.2

for m in xiaomi_touch nt36523_touch; do
 if [ ! -d "/sys/module/$m" ]; then /usr/sbin/insmod "/lib/modules/$(uname -r)/extra/$m.ko"; fi
done

ready=/sys/module/nt36523_touch/parameters/boot_fw_ready
for n in $(seq 1 200); do
    if [ -r "$ready" ]; then
        if grep -qx Y "$ready"; then exit 0; fi
    elif [ -r /proc/nvt_fw_version ] && grep -q '^fw_ver=[1-9]' /proc/nvt_fw_version; then
        exit 0
    fi
    sleep 0.1
done
echo 'NT36523 firmware did not become ready' >&2
exit 1
