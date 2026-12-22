#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Compare every LK reservation, including split pstore and 64-bit addresses."""
import os
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
OUT = HERE.parents[1] / "build/mainline"
BOARD = OUT / "images/mt6789-xiaomi-yunluo.dtb"
if os.environ.get("YUNLUO_TEST_PROFILE") == "ubuntu":
    OUT = OUT / "ubuntu"
    BOARD = OUT / "images/mt6789-xiaomi-yunluo-ubuntu.dtb"
FIXTURE = OUT / "lk.dtb"


def require(ok, message):
    if not ok:
        raise SystemExit(message)


def get(path, node, prop, fmt="x"):
    return subprocess.check_output(["fdtget", "-t", fmt, path, node, prop], text=True).strip()


def listing(path, node, option="-l"):
    return subprocess.check_output(["fdtget", option, path, node], text=True).splitlines()


def put(path, node, prop, *values, fmt="x"):
    subprocess.run(["fdtput", "-t", fmt, path, node, prop, *values], check=True)


def translate(src, dest, board=BOARD):
    tree = subprocess.check_output([OUT / "handoff", src, board])
    require(tree, "LK input was not recognized")
    dest.write_bytes(tree)


def reservations(path):
    data = path.read_bytes()
    off = struct.unpack_from(">I", data, 16)[0]
    result = []
    while True:
        base, size = struct.unpack_from(">QQ", data, off)
        if not size:
            return result
        result.append((base, size))
        off += 16


def regions(path):
    intervals = []
    for name in listing(path, "/reserved-memory"):
        node = "/reserved-memory/" + name
        props = listing(path, node, "-p")
        if "reg" not in props:
            require("reusable" in props and "size" in props, f"unknown reservation {name}")
            continue
        hi, lo, shi, slo = (int(x, 16) for x in get(path, node, "reg").split())
        start = hi << 32 | lo
        size = shi << 32 | slo
        framebuffer = "compatible" in props and get(path, node, "compatible", "s") == "mediatek,framebuffer"
        intervals.append((start, start + size, "no-map" in props or framebuffer))
    merged = []
    for start, end, nomap in sorted(intervals):
        require(not merged or merged[-1][1] <= start, "overlapping memory reservations")
        if merged and merged[-1][1:] == (start, nomap):
            start = merged.pop()[0]
        merged.append((start, end, nomap))
    return merged, len(intervals)


def verify(src, dst):
    translate(src, dst)
    require(dst.stat().st_size < 65536, "translated tree exceeds scratch space")
    require(get(dst, "/", "compatible", "s") == "xiaomi,yunluo mediatek,mt6789", "wrong board")
    require(get(src, "/memory", "reg") == get(dst, "/memory", "reg"), "changed memory map")
    require(reservations(src) == reservations(dst), "lost FDT header reservations")
    before, count = regions(src)
    after, total = regions(dst)
    require(before == after and total == count + 2, "changed protected memory intervals")
    args = get(dst, "/chosen", "bootargs", "s")
    require("rdinit=/yunluo/init" in args and "androidboot" not in args, "wrong command line")
    for prop in ("linux,initrd-start", "linux,initrd-end"):
        require(get(src, "/chosen", prop) == get(dst, "/chosen", prop), f"changed {prop}")
    require(get(dst, "/reserved-memory/ramoops@4811f000", "reg") == "0 4811f000 0 40000",
            "incompatible ramoops console layout")
    cpus = [n for n in listing(dst, "/cpus") if n.startswith("cpu@")]
    require(len(cpus) == 8, "missing CPUs")
    print(f"LK handoff: {count} fixed reservations, {total} output regions, memory coverage and flags OK")


def run():
    subprocess.run(["dtc", "-I", "dts", "-O", "dtb", "-o", FIXTURE, HERE / "lk.dts"], check=True)
    with tempfile.TemporaryDirectory(dir=OUT) as tmp:
        result = Path(tmp) / "translated.dtb"
        src = Path(tmp) / "test.dtb"
        verify(FIXTURE, result)
        if live := os.environ.get("LK_DTB"):
            verify(Path(live), result)
        require(not subprocess.check_output([OUT / "handoff", BOARD, BOARD]), "unexpected match")
        for node, prop, value in (
            ("/chosen", "linux,initrd-end", "58000000"),
            ("/chosen", "linux,initrd-start", "48090000"),
            ("/chosen", "linux,initrd-start", "0 0 0"),
            ("/memory", "reg", "0 40000000 0 80000000"),
            ("/reserved-memory/tee@44400000", "reg", "1 3ffff000 0 2000"),
            ("/reserved-memory", "#size-cells", "1"),
        ):
            shutil.copyfile(FIXTURE, src)
            put(src, node, prop, *value.split())
            p = subprocess.run([OUT / "handoff", src, BOARD], capture_output=True)
            require(p.returncode == 1 and not p.stdout, f"accepted invalid {node}/{prop}")
        for args in (("-r", "/reserved-memory/scp@44600000"),
                     ("-r", "/gpio-keys/hall_key"),
                     ("-d", "/reserved-memory/tee@44400000", "no-map"),
                     ("-d", "/chosen", "linux,initrd-end")):
            shutil.copyfile(FIXTURE, src)
            subprocess.run(["fdtput", args[0], src, *args[1:]], check=True)
            p = subprocess.run([OUT / "handoff", src, BOARD], capture_output=True)
            require(p.returncode == 1 and not p.stdout, f"unsafe fallback after dropping {args[-1]}")
        shutil.copyfile(FIXTURE, src)
        put(src, "/chosen", "linux,initrd-start", "0", "58000000")
        put(src, "/chosen", "linux,initrd-end", "0", "58200000")
        put(src, "/chosen", "atag,videolfb-fb_base_l", "52001000")
        verify(src, result)
        require(not listing(result, "/chosen"), "unexpected framebuffer with wrong address")
        print("LK handoff: negative cases, 32/64-bit initrd and display fallback OK")


if __name__ == "__main__":
    run()
