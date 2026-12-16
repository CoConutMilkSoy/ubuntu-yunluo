#!/bin/sh
set -eu
cd "$(dirname "$0")"
sha256sum -c SHA256SUMS
u=/etc/systemd/system
[ "$(readlink "$u/display-manager.service")" = /dev/null ]
[ -x /usr/local/lib/yunluo/radio/wait.sh ]
[ -f /usr/lib/systemd/system/gdm.service ]
for f in "$u/gdm.service.d/yunluo.conf" "$u/yunluo-bt.service.d/display.conf" "$u/yunluo-touch.service" /usr/local/lib/yunluo/touch-init.sh; do if [ -e "$f" ] || [ -L "$f" ]; then exit 1; fi; done
install -d "$u/gdm.service.d" "$u/yunluo-bt.service.d"
install -m 755 touch-init.sh /usr/local/lib/yunluo/touch-init.sh
install -m 644 yunluo-touch.service "$u/"
install -m 644 yunluo.conf "$u/gdm.service.d/"
install -m 644 display.conf "$u/yunluo-bt.service.d/"
systemctl daemon-reload
systemctl disable yunluo-console.service
systemctl enable yunluo-touch.service
systemctl unmask display-manager.service
ln -s /usr/lib/systemd/system/gdm.service "$u/display-manager.service"
systemctl daemon-reload
systemd-analyze verify graphical.target gdm.service yunluo-touch.service yunluo-bt.service
systemctl set-default graphical.target
sync
