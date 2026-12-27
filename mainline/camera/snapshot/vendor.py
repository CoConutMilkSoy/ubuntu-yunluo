#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Restore just the three empty platform-filtered crates in Ubuntu's vendor tree."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import tomllib


def restore(src, cache, pkg):
    name, version, checksum = (pkg[k] for k in ("name", "version", "checksum"))
    dest = src / "debian" / "missing-sources" / name
    stub = json.loads((dest / ".cargo-checksum.json").read_text())
    if stub["package"] != checksum:
        raise ValueError(f"{name}: vendor checksum differs from Cargo.lock")
    archive = cache / f"{name}-{version}.crate"
    if not archive.exists():
        with tempfile.NamedTemporaryFile(dir=cache) as tmp:
            subprocess.run(["curl", "--fail", "--location", "--silent", "--show-error",
                            "--retry", "2", "--max-time", "60", "-o", tmp.name,
                            f"https://static.crates.io/crates/{name}/{archive.name}"], check=True)
            if sha256(Path(tmp.name).read_bytes()).hexdigest() != checksum:
                raise ValueError(f"bad download for {name}")
            shutil.copyfile(tmp.name, archive)
    if sha256(archive.read_bytes()).hexdigest() != checksum:
        raise ValueError(f"bad archive for {name}")
    with tempfile.TemporaryDirectory(dir=dest.parent) as build:
        with tarfile.open(archive, "r:gz") as tar:
            tar.extractall(build, filter="data")
        new = Path(build) / archive.stem
        files = {str(p.relative_to(new)): sha256(p.read_bytes()).hexdigest()
                 for p in sorted(new.rglob("*")) if p.is_file()}
        (new / ".cargo-checksum.json").write_text(json.dumps({"files": files, "package": checksum}))
        if (dest / "src/lib.rs").stat().st_size:
            if stub["files"] != files:
                raise ValueError(f"{name} is already populated with different sources")
            return
        dest.rename(Path(build) / "stub")
        new.rename(dest)
        print(f"Restored {name} {version}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("src", type=Path)
    parser.add_argument("cache", type=Path)
    args = parser.parse_args()
    args.cache.mkdir(parents=True, exist_ok=True)
    packages = tomllib.loads((args.src / "Cargo.lock").read_text())["package"]
    for name in ("itoa", "zmij", "serde_json"):
        pkg, = [p for p in packages if p["name"] == name]
        restore(args.src, args.cache, pkg)


if __name__ == "__main__":
    main()
