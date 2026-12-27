#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Rebuild the patched Ubuntu arm64 package. Kernel builds use the cached deb.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
base="$root/build/mainline/snapshot"
cache="$base/pkgs"
mkdir -p "$cache" "$base/dist"
work="$base/package-build"
mkdir -m700 "$work"
trap 'rm -rf -- "$work"' EXIT
export LC_ALL=C.UTF-8 SOURCE_DATE_EPOCH=1798156800
fetch() {
    local name=$1 hash=$2 server=$3
    if [[ ! -f "$cache/$name" ]]; then
        curl --fail --location --retry 2 -o "$work/$name" "$server/pool/main/g/gnome-snapshot/$name"
        echo "$hash  $work/$name" | sha256sum --strict --quiet -c -
        mv "$work/$name" "$cache/"
    fi
    echo "$hash  $cache/$name" | sha256sum --strict --quiet -c -
}
fetch gnome-snapshot_50.0.orig.tar.bz2 \
    323bb12f091967124db0a2e6922c33df64630df2c5e8cc402b591782f06d50c4 https://archive.ubuntu.com/ubuntu
fetch gnome-snapshot_50.0-0ubuntu1.debian.tar.xz \
    a41b278a9cbe1a42ae70961232153800bb2cb73903483bbb3d43496a017e938e https://archive.ubuntu.com/ubuntu
fetch gnome-snapshot_50.0-0ubuntu1_arm64.deb \
    b408152d36e58dd550924f9539b23575a9146dd3e04060b4b828fda9b0ae2585 https://ports.ubuntu.com/ubuntu-ports
cd "$here"
rustc --edition 2024 --test -o "$work/geometry-test" - <<'RS'
extern crate self as aperture;
mod mount;
pub use mount::Mount;
#[path = "focus/geometry.rs"]
mod geometry;
RS
"$work/geometry-test"
mkdir "$work/src"
cd "$work/src"
tar --strip-components=1 -xf "$cache/gnome-snapshot_50.0.orig.tar.bz2"
tar -xf "$cache/gnome-snapshot_50.0-0ubuntu1.debian.tar.xz"
patch --fuzz=0 -p1 <"$here/snapshot-50.0.patch"
cp "$here/mount.rs" "$here/display.rs" aperture/src/
cp -r "$here/focus.rs" "$here/focus" src/widgets/
python3 -B "$here/vendor.py" "$PWD" "$cache"
mkdir -p .cargo
cat >.cargo/config.toml <<'TOML'
[source.crates-io]
replace-with = "debian"
[source.debian]
directory = "debian/missing-sources"
TOML
sed -e 's|@APP_ID@|"org.gnome.Snapshot"|g' -e 's|@GETTEXT_PACKAGE@|"snapshot"|g' \
    -e 's|@PKGDATADIR@|"/usr/share/snapshot"|g' -e 's|@LOCALEDIR@|"/usr/share/locale"|g' \
    -e 's|@VERSION@|"50.0"|g' -e 's/@PROFILE@/""/g' -e 's/@IS_DEVEL@/false/g' \
    src/config.rs.in >src/config.rs
export CARGO_TARGET_DIR="${CARGO_TARGET_DIR:-$base/target}"
export CARGO_PROFILE_RELEASE_LTO=false CARGO_PROFILE_RELEASE_OPT_LEVEL=2
export CARGO_PROFILE_RELEASE_CODEGEN_UNITS=16 CARGO_PROFILE_RELEASE_DEBUG=0
export CARGO_TARGET_AARCH64_UNKNOWN_LINUX_GNU_RUSTFLAGS="--remap-path-prefix=$PWD=/build/snapshot --remap-path-prefix=$root=/build/yunluo -C link-arg=-Wl,-z,relro,-z,now"
cargo build --target aarch64-unknown-linux-gnu --features=x11 --offline --locked --release
deb="$work/pkg"
dpkg-deb -R "$cache/gnome-snapshot_50.0-0ubuntu1_arm64.deb" "$deb"
install -m755 "$CARGO_TARGET_DIR/aarch64-unknown-linux-gnu/release/snapshot" "$deb/usr/bin/snapshot"
"${STRIP:-strip}" --strip-unneeded "$deb/usr/bin/snapshot"
readelf -h "$deb/usr/bin/snapshot" | grep -q 'Machine:.*AArch64'
# Ubuntu minimal images filter out /usr/share/doc files except copyright
# and changelogs. Keep the notices with the installed package.
for dep in itoa zmij; do
    cmp "debian/missing-sources/$dep/LICENSE-MIT" debian/missing-sources/serde_json/LICENSE-MIT
done
{
    printf '\nFiles: debian/missing-sources/itoa/* debian/missing-sources/zmij/*\n'
    printf 'Copyright: David Tolnay and contributors\nLicense: Expat\n'
    printf '\nFiles: debian/missing-sources/serde_json/*\n'
    printf 'Copyright: Erick Tryzelaar, David Tolnay and contributors\nLicense: Expat\n'
    printf '\nLicense: Expat\n'
    sed -e 's/^/ /' -e 's/^ $/ ./' debian/missing-sources/serde_json/LICENSE-MIT
} >>"$deb/usr/share/doc/gnome-snapshot/copyright"
cd "$deb"
size=$(du -sk --apparent-size usr | cut -f1)
sed -i -e 's/50\.0-0ubuntu1/50.0-0ubuntu1+yunluo1/g' -e "s/^Installed-Size:.*/Installed-Size: $size/" DEBIAN/control
find usr -type f -print0 | LC_ALL=C sort -z | xargs -0 md5sum >DEBIAN/md5sums
find . -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +
dpkg-deb --root-owner-group -Zxz -z6 --build . "$base/dist/"
cd "$base"
sha256sum dist/gnome-snapshot_50.0-0ubuntu1+yunluo1_arm64.deb
