#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Check the compiled ARM64 3A algorithms against the pinned MT6789 libraries."""
import argparse
from bisect import bisect_left
from collections import Counter
import json
from pathlib import Path
import random
import struct
import subprocess

from audit import GROUPS
from fields import Interpolation
from firmware import Library, call, check, u32
from photometry import Color, Highlights, Shading
from scenes import Sensor
from tiles import ROOT

BUILD = ROOT / "build/mainline/ubuntu/camera"
RUN = ["qemu-aarch64", "-L", BUILD / "sysroot", BUILD / "test-redmiaiq"]


def run_interpolator(probe, sensor, key, iso):
    raw, axis = sensor.preview(key)
    size, remainder = divmod(len(raw), len(axis))
    check(not remainder, key)
    hi = max(1, min(bisect_left(axis, iso), len(axis) - 1))
    high, low, out = 0x500000, 0x510000, 0x520000
    address, four = probe.funcs[key]
    cpu = probe.cpu
    cpu.mem_write(high, raw[hi * size:(hi + 1) * size])
    cpu.mem_write(low, raw[(hi - 1) * size:hi * size])
    cpu.mem_write(out, bytes(size))
    args = [0, 0, high, low, high, low] if four else [high, low]
    call(cpu, address, iso, axis[hi], axis[hi - 1], *args, out)
    return struct.unpack(f"<{size // 4}I", cpu.mem_read(out, size))


def stream(sensor, n):
    rng = random.Random(6789)
    iso = sensor.iso[0]
    for i in range(n):
        lv = rng.randint(-60, 160)
        ct = rng.randint(1500, 8800)
        gain = rng.randint(75, iso[-1] + 400)
        red, blue = rng.randint(500, 1100), rng.randint(590, 1060)
        if i < len(iso) * 3:
            gain = iso[i // 3] + (i % 3) - 1
        if i < len(sensor.lv) * 3:
            lv = sensor.lv[i // 3] + (i % 3) - 1
        if i < 12:
            ct = (2200, 3400, 5800)[i % 3]
        elif i < 24:
            lv = (0, 30, 85, 120)[i % 4]
        yield red, blue, lv, ct, gain


def compare(folder, name, probe, count):
    sensor = Sensor(folder, name)
    table = json.loads((BUILD / "iqfiles/fields.json").read_text())
    profile = BUILD / "iqfiles" / (name + ".json")
    color = Color(folder, sensor)
    highlights = Highlights(folder, sensor)
    vectors = list(stream(sensor, count))
    result = subprocess.check_output([*RUN, name, profile, "--replay"],
                                     input=b"".join(struct.pack("<5i", *v) for v in vectors))
    errors = Counter()
    checks = 0
    pos = 0

    def take(n, fmt="I"):
        nonlocal pos
        values = struct.unpack_from(f"<{n}{fmt}", result, pos)
        pos += 4 * n
        return values

    def equal(field, actual, expected):
        nonlocal checks
        checks += 1
        if actual != expected:
            if not errors[field] and len(errors) < 15:
                print(name, field, vector, "got", actual, "expected", expected)
            errors[field] += 1

    for vector in vectors:
        r, b, lv, ct, iso = vector
        equal("CCM", list(take(9, "i")), color.frame(lv, r, b))
        equal("HLR", take(1)[0], struct.unpack_from("<I", highlights.registers(lv, ct), 60)[0])
        black = take(4, "i")
        for group in ("obc", "dm", "ynr", "bpc", "cnr", "abf", "ccr", "ee"):
            key, _, size = GROUPS[group]
            ref = run_interpolator(probe, sensor, key, iso)
            words = take(15 if group == "obc" else size)
            if group == "obc":
                equal("OBC", black, tuple(v - (1 << 22) + 256 for v in ref[15:19]))
            for field, (i, shift, bits) in table[group].items():
                mask = (1 << bits) - 1
                equal(field, (words[i] >> shift) & mask, (ref[i] >> shift) & mask)
        lut = run_interpolator(probe, sensor, "YNR_TBL", iso)
        for i, (word, ref) in enumerate(zip(take(256), lut, strict=True)):
            equal(f"YNR_LUT[{i}]", word, ref)
    check(pos == len(result), "incorrect frame stride")
    print(name, count, "frames,", checks, "comparisons,", sum(errors.values()), "differences")
    return not errors


def compare_lsc(folder, calibration):
    oracle = Shading(folder)
    grids = [[8192, 10240, 12288, 14336] * 225]
    for seed in (1234, 1235, 1236):
        rng = random.Random(seed)
        grids.append([rng.randrange(8000, 17000) for _ in range(900)])
    for path in calibration:
        grids.append(struct.unpack("<900H", path.read_bytes()))
    inputs = bytearray()
    for grid in grids:
        for flip in range(4):
            inputs.extend(struct.pack("<I900H", flip, *grid))
    actual = subprocess.check_output([*RUN, "--lsc"], input=inputs)
    pos = 0
    for i, grid in enumerate(grids):
        for flip in range(4):
            order = [grid[((14 - y if flip & 2 else y) * 15 +
                           (14 - x if flip & 1 else x)) * 4 + (phase ^ flip)]
                     for y in range(15) for x in range(15) for phase in range(4)]
            expected = oracle.convert(order)
            check(actual[pos:pos + len(expected)] == expected, ("LSC", i, flip))
            pos += len(expected)
    check(pos == len(actual), "LSC length")
    print(f"LSC: {4 * len(grids)} grids, {pos // 2} words identical")


def check_metering(folder):
    core = Library(folder, "lib3a.ae.core").emulator()
    manager = Library(folder, "libcam.hal3a.v3.ae").emulator()
    for sensor in ("gc08a3", "hi846"):
        ae = json.loads((BUILD / "iqfiles" / (sensor + ".json")).read_text())["ae"]
        for i, (_, analogue, digital) in enumerate(ae["program"]):
            iso = call(core, 0x334C4, 0, 1024, 100, analogue, digital)
            check(iso == ((analogue * digital >> 10) * 100 + 512) // 1024, (sensor, i, "ISO"))
            bv = ae["max_bv"] - i
            manager.mem_write(0x500E88, struct.pack("<i", bv))
            lv = call(manager, 0x4A864, 0x500000, 0)
            check(lv == bv + 50, (sensor, i, "LV"))
        print(sensor, len(ae["program"]), "P-line ISO and BV to LV conversions OK")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("vendor", type=Path)
    parser.add_argument("--count", type=int, default=256)
    parser.add_argument("--grid", type=Path, action="append", default=[],
                        help="optional 15x15x4 little-endian Q13 grid, no EEPROM header")
    args = parser.parse_args()
    check(args.count >= 24, "need at least 24 frames for boundary cases")
    check_metering(args.vendor)
    probe = Interpolation(Library(args.vendor, "libcam.isptuning"))
    probe.cpu.mem_write(0x1462AC, u32(0))
    ok = [compare(args.vendor, sensor, probe, args.count) for sensor in ("gc08a3", "hi846")]
    compare_lsc(args.vendor, args.grid)
    check(all(ok), "ARM64 IQ comparison failed")


if __name__ == "__main__":
    main()
