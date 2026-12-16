#!/bin/sh
set -eu
systemctl stop gdm.service
systemctl disable yunluo-touch.service
u=/etc/systemd/system
if [ "$(readlink -f "$u/display-manager.service")" = /usr/lib/systemd/system/gdm.service ]; then unlink "$u/display-manager.service"; fi
systemctl mask display-manager.service
for f in "$u/gdm.service.d/yunluo.conf" "$u/yunluo-bt.service.d/display.conf"; do if [ -f "$f" ]; then mv "$f" "$f.disabled"; fi; done
systemctl daemon-reload
systemctl enable --now yunluo-console.service
