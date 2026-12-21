#!/usr/bin/env bash
# Maintainers only: run on a dedicated native ARM64 build host, never a live device root.
set -euo pipefail
cd "$(dirname "$0")/../.."
[[ $EUID == 0 && $(uname -m) == aarch64 ]] || { echo 'Use a dedicated native ARM64 builder as root.' >&2; exit 1; }
mkdir -p build/base runtime/base
work=$(mktemp -d "$PWD/build/base/job.XXXXXXXX")
echo "Base working directory: $work"
r=$work/system
mkdir -m 755 "$r"
base=ubuntu-26.04-minimal-cloudimg-arm64-root.tar.xz
(cd runtime; sha256sum --quiet -c SHA256SUMS; cd ubuntu; gpgv --keyring /usr/share/keyrings/ubuntu-cloudimage-keyring.gpg SHA256SUMS.gpg SHA256SUMS; grep -F " *$base" SHA256SUMS | sha256sum -c -)
tar --numeric-owner --xattrs --acls -xJpf "runtime/ubuntu/$base" -C "$r"
mkdir -p "$r/pool"
sed -i -E 's#http://(archive|security)\.ubuntu\.com/ubuntu/#https://ports.ubuntu.com/ubuntu-ports/#g' "$r/etc/apt/sources.list.d/ubuntu.sources"
bwrap --unshare-pid --unshare-net --unshare-ipc --unshare-uts --die-with-parent \
 --cap-add CAP_CHOWN --cap-add CAP_DAC_OVERRIDE --cap-add CAP_FOWNER --cap-add CAP_FSETID \
 --cap-add CAP_SETGID --cap-add CAP_SETUID --cap-add CAP_SETFCAP \
 --bind "$r" / --proc /proc --dev /dev --tmpfs /run --tmpfs /tmp \
 --ro-bind "$PWD/runtime/packages" /pool --clearenv --setenv PATH /usr/sbin:/usr/bin:/sbin:/bin \
 --setenv HOME /root --setenv LC_ALL C --setenv DEBIAN_FRONTEND noninteractive \
 --chdir / /bin/bash -se <<'GUEST' 2>&1 | tee "$work/install.log"
set -euo pipefail
[[ $(dpkg --print-architecture) == arm64 && ! -e /usr/sbin/policy-rc.d ]]
printf '#!/bin/sh\nexit 101\n' >/usr/sbin/policy-rc.d
chmod 755 /usr/sbin/policy-rc.d
mkdir /run/no-sources; touch /run/empty.list
pkgs=(/pool/*.deb); [[ ${#pkgs[@]} == 558 ]]
apt-get -o Dpkg::Use-Pty=0 -o Dir::Etc::sourcelist=/run/empty.list -o Dir::Etc::sourceparts=/run/no-sources --no-install-recommends --no-remove -y install "${pkgs[@]}"
unlink /usr/sbin/policy-rc.d
audit=$(dpkg --audit); [[ -z $audit ]] || { echo "$audit"; exit 1; }
useradd -M -s /bin/bash -G sudo,video,render yunluo
usermod -aG video,render gdm
locale-gen zh_CN.UTF-8
update-locale LANG=zh_CN.UTF-8
systemctl --root=/ enable serial-getty@ttyGS0.service NetworkManager.service bluetooth.service upower.service
systemctl --root=/ set-default graphical.target
: > /etc/machine-id
GUEST
python3 scripts/image/base.py validate "$r"
name=ubuntu-26.04-gnome50-arm64.tar.zst
tar --zstd --numeric-owner --xattrs --xattrs-include='*' --acls -cpf "$work/$name" -C "$r" .
(cd "$work"; sha256sum "$name" >SHA256SUMS)
echo "Review before publishing: $work/$name and $work/SHA256SUMS"
