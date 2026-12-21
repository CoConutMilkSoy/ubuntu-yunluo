#!/bin/bash
set -euo pipefail
[[ $(dpkg --print-architecture) == arm64 && ! -e /usr/sbin/policy-rc.d ]]
printf '#!/bin/sh\nexit 101\n' >/usr/sbin/policy-rc.d
chmod 755 /usr/sbin/policy-rc.d
mkdir -p /run/no-sources; touch /run/empty.list
pkgs=(/pool/*.deb); [[ ${#pkgs[@]} == 558 ]]
apt-get -o Dpkg::Use-Pty=0 -o Dir::Etc::sourcelist=/run/empty.list -o Dir::Etc::sourceparts=/run/no-sources --no-install-recommends --no-remove -y install "${pkgs[@]}"
unlink /usr/sbin/policy-rc.d
audit=$(dpkg --audit); [[ -z $audit ]] || { echo "$audit"; exit 1; }
gnome-shell --version
useradd -M -s /bin/bash -G sudo,video,render yunluo
usermod -aG video,render gdm
locale-gen zh_CN.UTF-8
update-locale LANG=zh_CN.UTF-8
systemctl --root=/ enable serial-getty@ttyGS0.service NetworkManager.service bluetooth.service upower.service
systemctl --root=/ set-default graphical.target
: > /etc/machine-id
