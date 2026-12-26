# SPDX-License-Identifier: GPL-3.0-only
"""Single-exposure MT6789 colour, highlight recovery and calibration oracles."""
import struct

from firmware import Library, call, check, result, u64, x


def unpack_matrix(raw):
    words = struct.unpack_from("<6I", raw)
    return [(value + 4096) % 8192 - 4096
            for a, b in zip(words[::2], words[1::2]) for value in (a, a >> 16, b)]


def color_tables(sensor):
    records, _ = sensor.preview("CCM")
    check(len(records) == len(sensor.lv) * 376, "CCM LV records")
    count, *weights = struct.unpack_from("<4I", records)
    check(count == 5, "CCM illuminants")
    lights = [struct.unpack_from("<3I", records, 256 + 12 * i) for i in range(count)]
    tables = []
    for i in range(len(sensor.lv)):
        row = records[376 * i:376 * (i + 1)]
        check(row[:16] == records[:16] and row[256:] == records[256:376], "CCM axes")
        matrices = [unpack_matrix(row[16 + j * 24:]) for j in range(count)]
        # HI846's two warm matrices at LV 1.0 sum to 511 before BlendCCM
        # recalculates the diagonal from the six off-diagonal values.
        check(all(sum(m[j:j + 3]) in (511, 512) for m in matrices for j in (0, 3, 6)),
              "CCM row sum")
        tables.append(matrices)
    overrides = [{"lv": lv, "matrices": table}
                 for lv, table in zip(sensor.lv, tables) if table != tables[0]]
    return {"weights": weights, "lv": sensor.lv, "illuminants": lights,
            "matrices": tables[0], "overrides": overrides}


def metering(sensor):
    ae, _ = sensor.preview("AE")
    awb, _ = sensor.preview("AWB")
    minimum, maximum, base_iso, step = struct.unpack_from("<4I", ae, 48)
    check((minimum, maximum, base_iso, step) == (1024, 16384, 100, 16), "gain scale")
    target16, target = struct.unpack_from("<2I", ae, 1184 * 4)
    check(target16 == 16 * target, "AE target")
    lights = [struct.unpack_from("<3I", awb, 332 + 12 * i) for i in range(6)]
    # The rotated AWB X coordinates are relative to D65. Reference points
    # TL84 and CWF have distinct chromaticities at similar temperatures.
    rotated = struct.unpack_from("<12i", awb, 66 * 4)[::2]
    temperature = struct.unpack_from("<5i", awb, 216 * 4)
    axis = struct.unpack_from("<5i", awb, 221 * 4)
    check(tuple(rotated[i] - rotated[-1] for i in (0, 1, 2, 4, 5)) == axis, "AWB CCT axis")
    cct = list(temperature)
    fraction = (rotated[3] - rotated[2]) / (rotated[4] - rotated[2])
    cct.insert(3, round(1 / ((1 - fraction) / temperature[2] + fraction / temperature[3])))
    focus = []
    if sensor.name == "gc08a3":
        af, _ = sensor.preview("AF")
        base, n, count, _, _ = struct.unpack_from("<5I", af, 256)
        check(n == count == 17, "AF positions")
        focus = [base + v for v in struct.unpack_from("<17I", af, 276)]
    return {"max_bv": sensor.max_bv, "exposures": sensor.ae_count, "target": target,
            "awb": lights, "cct": cct, "focus": focus}


class Highlights:
    """hlr_main consumes a 312-byte NVRAM table, not register words."""

    def __init__(self, folder, sensor):
        self.lib = Library(folder, "libaaa_ltmx")
        self.cpu = self.lib.emulator(self.hook)
        data, _ = sensor.preview("HLR")
        self.cpu.mem_write(0x500000, data)
        words = struct.unpack("<78I", data)
        check(words[70] == 0, "unexpected custom HDR transfer function")
        self.table = {"lv": words[:4], "cct": words[4:7],
                      "grid": list(struct.iter_unpack("<3I", data[88:232]))}

    def hook(self, cpu, pc, size, data):
        if self.lib.plt[pc].name in ("__system_property_get", "atoi"):
            result(cpu)
        else:
            self.lib.memory(cpu, pc, size, data)

    def registers(self, lv, cct, digital=1024):
        # P2 linear, 12-bit data, unity HDR ratio. G, G, R, B are Q12.
        args = struct.pack("<14iQQ", lv, cct, 100, 0, 12, 0, *([digital * 4] * 4),
                           0, 0, 0, 0, 0x500000, 0)
        self.cpu.mem_write(0x510000, args)
        self.cpu.mem_write(0x520000, bytes(240))
        call(self.cpu, 0x694, 0x510000, 0x520000)
        vals = struct.unpack("<39I", self.cpu.mem_read(0x520000, 156))
        # HlrMgr::calculateHLR appends the tile geometry and R1 fields
        # in a different order from the packed copy returned by hlr_main.
        return bytes(self.cpu.mem_read(0x520000 + 160, 64)) + struct.pack(
            "<3I", vals[36], vals[37] | (vals[38] << 16), vals[35])


class Color:
    """Replay SmoothCCM with both neighbouring LV records and the two-frame history."""

    def __init__(self, folder, sensor):
        self.lib = Library(folder, "libcamalgo.ispfeature")
        self.cpu = self.lib.emulator(self.hook)
        self.lv = sensor.lv
        records, _ = sensor.preview("CCM")
        for i in range(len(self.lv)):
            record = records[376 * i:376 * (i + 1)]
            gains = struct.iter_unpack("<3I", record[256:])
            packed = record[:256] + b"".join(struct.pack("<3H", r, b, g) for r, g, b in gains)
            self.cpu.mem_write(0x500000 + 512 * i, packed)

    def hook(self, cpu, pc, size, data):
        name = self.lib.plt[pc].name
        if pc == 0x4120:
            result(cpu, 0x770000)
        elif name == "property_get":
            cpu.mem_write(x(cpu, 1), b"0\0")
            result(cpu, 1)
        elif pc in (0x40E0, 0x4100, 0x4140, 0x4160, 0x4170):
            result(cpu)
        else:
            self.lib.memory(cpu, pc, size, data)

    def frame(self, lv, red, blue):
        hi = next((i for i, stop in enumerate(self.lv) if stop >= lv), len(self.lv) - 1)
        lo = hi - 1 if hi and lv < self.lv[hi] else hi
        self.cpu.mem_write(0x560000, struct.pack("<h4H", lv, red, 512, blue, 0))
        rc = call(self.cpu, 0x28E8, 3, 9, 0x600000, 0x600100, self.lv[hi], self.lv[lo],
                  0x500000 + hi * 512, 0x500000 + lo * 512, 0x560000, 0x520000, 0x570000)
        check(not rc, "SmoothCCM")
        return unpack_matrix(self.cpu.mem_read(0x600000, 24))


class Shading:
    def __init__(self, folder):
        self.lib = Library(folder, "libcamalgo.lsc")
        self.cpu = self.lib.emulator(self.hook)
        self.cpu.mem_write(0x4D598, u64(0x4EBC8))

    def hook(self, cpu, pc, size, data):
        if pc in (0x4BA00, 0x4B9F0):
            result(cpu)
        else:
            self.lib.memory(cpu, pc, size, data)

    def convert(self, grid):
        self.cpu.mem_write(0x500000, struct.pack("<900f", *(v / 8192 for v in grid)))
        call(self.cpu, 0x27C1C, 0x500000, 0x510000, 15, 15, 1632, 1224, 0x600000, 0x20000)
        return bytes(self.cpu.mem_read(0x510000, 14 * 14 * 96))
