#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Build redmiaiq against the exact ARM64 shared libraries in the Ubuntu image."""
import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from prepare import ROOT, fetch

PACKAGES = {
    "g/glibc/libc6-dev_2.43-2ubuntu2_arm64.deb":
        "26060610ffbcb3e7260d113e659dbedfe0bacd5dd116affa3bde72431184d328",
    "j/jansson/libjansson-dev_2.14-2build4_arm64.deb":
        "d03d70b20e7129dd4fad3a6c4e56b862287c2e5976cd060db751e4e73c7c0580",
    "o/openssl/libssl-dev_3.5.5-1ubuntu3_arm64.deb":
        "c7d1c83ac45ac6abe60e8cf3c99b56fdfef8506b4130767718ce8e90d876c7f2",
}
LIBS = ("ld-linux-aarch64.so.1", "libc.so.6", "libm.so.6", "libcrypto.so.3",
        "libjansson.so.4", "libjansson.so.4.14.0", "libgcc_s.so.1",
        "libz.so.1", "libz.so.1.3.1", "libzstd.so.1", "libzstd.so.1.5.7")


def prepare_sysroot(destination):
    base = ROOT / "runtime/base"
    archive = base / "ubuntu-26.04-gnome50-arm64.tar.zst"
    stamp = hashlib.sha256(Path(__file__).read_bytes() + (base / "SHA256SUMS").read_bytes()).hexdigest()
    if (destination / ".version").is_file() and (destination / ".version").read_text() == stamp:
        return
    subprocess.run(["sha256sum", "--quiet", "-c", "SHA256SUMS"], cwd=base, check=True)
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=destination.parent) as tmp:
        tree = Path(tmp) / "root"
        tree.mkdir()
        for package, digest in PACKAGES.items():
            path = fetch("https://ports.ubuntu.com/ubuntu-ports/pool/main/" + package, digest)
            subprocess.run(["dpkg-deb", "-x", path, tree], check=True)
        subprocess.run(["tar", "--zstd", "-xf", archive, "-C", tree,
                        "./usr/lib/ld-linux-aarch64.so.1",
                        *["./usr/lib/aarch64-linux-gnu/" + lib for lib in LIBS]], check=True)
        (tree / "lib").symlink_to("usr/lib")
        (tree / ".version").write_text(stamp)
        if destination.exists():
            if not (destination / ".version").is_file():
                raise SystemExit(f"Not a managed sysroot: {destination}")
            destination.rename(Path(tmp) / "old")
        tree.rename(destination)


if __name__ == "__main__":
    prepare_sysroot(ROOT / "build/mainline/ubuntu/camera/sysroot")
