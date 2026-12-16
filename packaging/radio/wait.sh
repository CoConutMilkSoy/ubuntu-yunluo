#!/bin/sh
set -eu
for n in $(seq 1 60); do
 case "$1" in
 ready) if [ -f /run/yun-radio/ready ]; then exit 0; fi;;
 wifi) if [ -d /sys/class/net/wlan0 ]; then exit 0; fi;;
 panel) if grep -qx enabled /sys/class/drm/card0-DSI-1/enabled; then sleep 2; exit 0; fi;;
 esac
 sleep 0.5
done
exit 1
