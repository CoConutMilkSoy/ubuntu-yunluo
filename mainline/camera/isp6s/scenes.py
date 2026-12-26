# SPDX-License-Identifier: GPL-3.0-only
"""Decode the sensor-specific IdxMgr mask tables and verify against IdxMask."""
from collections import defaultdict
import re
import struct

from firmware import Library, call, check, get32, get64, result, set_x, string, u64, x

# _CAM_IDX_QRY_COMB_ stores the dimensions in 32-bit slots. Only the lower
# 16 bits are consumed by genKey. The final ten slots are ISO group indices.
PREVIEW = (0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0)
ISO_OFFSET = {"gc08a3": 0x133CAC, "hi846": 0x101308}
LV_OFFSET = {"gc08a3": 0x133B70, "hi846": 0x101160}
AE_PREVIEW = {"gc08a3": 0x133880, "hi846": 0x100F90}


class Sensor:
    def __init__(self, folder, sensor):
        self.name = sensor
        self.mapping = Library(folder, "libmtkcam_mapping_mgr")
        cpu = self.mapping.emulator()
        self.modules = [string(cpu, get64(cpu, 0x13008 + i * 8)) for i in range(69)]
        self.profiles = [string(cpu, get64(cpu, 0x13238 + i * 8)) for i in range(131)]
        check(self.profiles[0] == "Preview", "unexpected profile numbering")
        self.index = Library(folder, sensor + "_mipi_raw_IdxMgr")
        self.cpu = cpu = self.index.emulator()
        self.sizes = struct.unpack("<16H", cpu.mem_read(0x4008, 32))
        self.tables = {}
        for i, name in enumerate(self.modules):
            # impGetDefaultData(type=10) copies 600 bytes from 0x4008.
            ptr = get64(cpu, 0x4028 + i * 8)
            kind, n, dims, expand, count, words, rows = struct.unpack(
                "<HH4xQQIIQ", cpu.mem_read(ptr, 40)
            )
            check(kind == 0 and n <= 11 and words <= 8, name)
            dims = struct.unpack(f"<{n}H", cpu.mem_read(dims, 2 * n))
            strides = struct.unpack("<3H", cpu.mem_read(expand, 6))
            masks = []
            for j in range(count):
                address, base, scene, group, fixed = struct.unpack(
                    "<Q4H", cpu.mem_read(rows + j * 16, 16)
                )
                mask = int.from_bytes(cpu.mem_read(address, 4 * words), "little")
                masks.append((mask, base, scene, group, fixed))
            self.tables[name] = dims, strides, masks

        tuning = Library(folder, sensor + "_mipi_raw_tuning")
        self.records = defaultdict(dict)
        for name, (address, length) in tuning.objects.items():
            m = re.fullmatch(sensor + r"mipiraw_(.+)_(\d+)", name)
            if not m:
                continue
            offset, = tuning.elf.address_offsets(address, length)
            self.records[m[1]][int(m[2])] = tuning.raw[offset:offset + length]
        check(set(self.records) == set(self.modules) - {"GGM_E2E"}, "sensor module list")
        self.iso = []
        for i in range(10):
            count, *values = struct.unpack_from("<H2x20I", tuning.raw, ISO_OFFSET[sensor] + 84 * i)
            group = values[:count]
            check(1 <= count <= 20 and sorted(set(group)) == group, "ISO groups")
            self.iso.append(group)
        count, *levels = struct.unpack_from("<H6h", tuning.raw, LV_OFFSET[sensor])
        self.lv = levels
        check(count == len(self.lv) and sorted(set(self.lv)) == self.lv, "LV axis")
        self.ct = struct.unpack_from("<10h", tuning.raw, ISO_OFFSET[sensor] + 840)
        table, self.ae_count, _, self.max_bv = struct.unpack_from(
            "<4i", tuning.raw, AE_PREVIEW[sensor])
        check(table == 0 and 100 <= self.ae_count <= 200, "preview exposure table")

    def query(self, name, query=PREVIEW, lv=0, ct=0, iso=0):
        dims, (lv_step, ct_step, iso_step), masks = self.tables[name]
        key = 0
        offset = 0
        for dim in dims:
            check(0 <= query[dim] < self.sizes[dim], f"invalid dimension {dim}")
            key |= 1 << (offset + query[dim])
            offset += self.sizes[dim]
        for mask, base, scene, group, fixed in masks:
            if key & ~mask:
                continue
            row = base if fixed else base + lv * lv_step + ct * ct_step + iso * iso_step
            return row, scene, group, base, fixed
        return None

    def preview(self, name):
        _, _, group, base, _ = self.query(name)
        return self.records[name][base], self.iso[group]

    def report(self):
        reports = {}
        for name in self.modules:
            dims, strides, rows = self.tables[name]
            reports[name] = {
                "dimensions": dims, "lv_ct_iso_strides": strides, "mask_rows": len(rows),
                "preview": self.query(name), "video": self.query(name, (1, *PREVIEW[1:])),
                "capture": self.query(name, (2, *PREVIEW[1:])),
                "record_sizes": {k: len(v) for k, v in self.records.get(name, {}).items()},
            }
        return {"profiles": self.profiles, "dimensions": self.sizes, "iso": self.iso,
                "lv": self.lv, "ct": self.ct, "max_bv": self.max_bv,
                "modules": reports}


class MappingOracle:
    """Run the pinned query implementation on a relocated copy of each table."""

    def __init__(self, sensor):
        self.lib = sensor.mapping
        self.sensor = sensor
        self.cpu = cpu = self.lib.emulator(self.hook)
        self.obj, self.args, self.output = 0x500000, 0x520000, 0x540000
        cpu.mem_write(0x400000, bytes(sensor.cpu.mem_read(0, 0x20000)))
        for i in range(len(sensor.modules)):
            ptr = get64(sensor.cpu, 0x4028 + i * 8)
            for off in (8, 16, 32):
                self.relocate(ptr + off)
            rows = get64(sensor.cpu, ptr + 32)
            for j in range(get32(sensor.cpu, ptr + 24)):
                self.relocate(rows + 16 * j)

    def relocate(self, address):
        self.cpu.mem_write(0x400000 + address, u64(0x400000 + get64(self.sensor.cpu, address)))

    def hook(self, cpu, pc, size, data):
        name = self.lib.plt[pc].name
        if name in ("mtkcam_testLog", "__android_log_print", "_ZdlPv", "_ZdaPv"):
            result(cpu)
        elif name == "_ZnamRKSt9nothrow_t":
            self.heap += 0x800
            result(cpu, self.heap)
        elif pc == 0x12260:
            # The first vector expansion reserves space for all 23 dimensions.
            cpu.mem_write(0x700000, bytes(cpu.mem_read(x(cpu, 1), 2)))
            cpu.mem_write(x(cpu, 0), struct.pack("<3Q", 0x700000, 0x700002, 0x700100))
            result(cpu)
        else:
            self.lib.memory(cpu, pc, size, data)

    def verify(self):
        comparisons = 0
        for i, name in enumerate(self.sensor.modules):
            if not self.sensor.tables[name][2]:
                continue
            ptr = get64(self.sensor.cpu, 0x4028 + i * 8)
            self.heap = 0x600000
            call(self.cpu, 0x91B8, self.obj)
            call(self.cpu, 0x9278, self.obj, i, 0x400000 + ptr, 0x404008)
            for pf in range(len(self.sensor.profiles)):
                query = (pf, *PREVIEW[1:])
                match = self.sensor.query(name, query, 1, 2, 3)
                if not match:
                    continue
                self.cpu.mem_write(self.args, struct.pack("<23I", *query, 1, 2, *([3] * 10)))
                self.cpu.mem_write(self.output, bytes(32))
                set_x(self.cpu, 8, self.output)
                call(self.cpu, 0x96A0, self.obj, self.args)
                actual = struct.unpack("<HH12xHHH", self.cpu.mem_read(self.output, 22))
                check(match == actual, (name, pf, match, actual))
                comparisons += 1
        return comparisons
