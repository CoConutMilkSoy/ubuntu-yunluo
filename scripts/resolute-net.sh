#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
r="$PWD/downloads/resolute/net-apt"
mkdir -p "$r/lists/partial" "$r/archives/partial" "$r/empty" "$r/state" "$r/log"
export APT_CONFIG="$r/apt.conf"
cat >"$APT_CONFIG" <<CFG
Dir::Etc::main "-";
Dir::Etc::parts "$r/empty";
Dir::Etc::sourcelist "$r/resolute.list";
Dir::Etc::sourceparts "$r/empty";
Dir::Etc::preferences "$r/empty/no-prefs";
Dir::Etc::preferencesparts "$r/empty";
Dir::State "$r/state";
Dir::State::status "$r/status";
Dir::State::lists "$r/lists";
Dir::Cache "$r";
Dir::Cache::archives "$r/archives";
Dir::Log "$r/log";
APT::Architecture "arm64";
APT::Architectures { "arm64"; };
Acquire::Languages "none";
APT::Update::Error-Mode "any";
CFG
for suite in resolute resolute-updates resolute-backports resolute-security; do
 printf 'deb [arch=arm64 signed-by=/usr/share/keyrings/ubuntu-archive-keyring.gpg] https://ports.ubuntu.com/ubuntu-ports/ %s main universe\n' "$suite"
done >"$r/resolute.list"
f=downloads/resolute/ubuntu-26.04-minimal-cloudimg-arm64-root.tar.xz
printf '%s  %s\n' 69883e323e0bac20c0eddf9070f0f4d2de188c45b071cb9be5d1c5f0971b4798 "$f" |sha256sum -c -
tar -xJOf "$f" var/lib/dpkg/status >"$r/status"
test -s "$r/status"
apt-get update
apt-get -s --no-remove --no-install-recommends install network-manager wpasupplicant bluez >"$r/plan"
cat "$r/plan"
if grep -Eq '^(Remv |Inst [^ ]+ \[)' "$r/plan";then echo 'Review required: upgrade or removal';exit 1;fi
apt-get -y --download-only --no-remove --no-install-recommends install network-manager wpasupplicant bluez
cd "$r/archives"
for f in *.deb;do case "$(dpkg-deb -f "$f" Architecture)" in arm64|all) :;; *) exit 1;; esac;done
sha256sum ./*.deb >SHA256SUMS
