# SPDX-License-Identifier: GPL-3.0-only
"""Decode TPIPE input/output using the original MT6789 tile generator."""
from pathlib import Path
import runpy
import struct
import sys

from firmware import Library, call, check, get32, get64, result, set_x, string, u32, x

ROOT = Path(__file__).resolve().parents[3]
CONFIG, DESC, WORK = 0x300000, 0x400000, 0x500000
SHADING = {
    0x8C: 1, 0xE8: 1, 0x334: 1344, 0x448: 1, 0x44C: 58, 0x450: 13,
    0x454: 62, 0x458: 43, 0x45C: 13, 0x460: 53,
}
DETAIL = {
    0xE4: 1, 0x128: 1,  # Bayer BPC, HLR
    0x174: 1, 0x538: 1, 0x53C: 1, 0x540: 3, 0x544: 0, 0x548: 0, 0x54C: 1,  # CNR
    0x190: 1, 0x560: 2048, 0x564: 2048, 0x1A4: 1,  # SLK3, NDG2
    0x1D4: 1, 0x194: 1, 0x568: 2048, 0x56C: 2048,  # EE, SLK4
    0x588: 1,  # EE selector
}


def verify_soc_mask(folder):
    """Check both debug and quiet branches of the shipped ISP6s merge."""
    lib = Library(folder, "libdip_postproc")
    cpu = lib.emulator()
    pipe = 0x200000
    for entry, end, offset, mask in ((0x3CDC4, 0x3CDD0, 100, 1 << 13),
                                     (0x3CE44, 0x3CE50, 116, 1),
                                     (0x3CEE0, 0x3CEEC, 116, 1)):
        for value in (0xFFFFFFFF, 0x10203040, mask, 0):
            cpu.mem_write(pipe + offset, u32(value))
            set_x(cpu, 19, pipe)
            call(cpu, entry, stop=end)
            check(get32(cpu, pipe + offset) == value & ~mask, "unexpected ISP variant")


def cq_table(folder):
    data = Library(folder, "libdip_drv").raw
    cq = []
    for i in range(150):
        addr, count, ordinal = struct.unpack_from("<3I", data, 0x57BC + i * 12)
        check(addr % 4 == 0 and 1 <= count <= 1024 and addr + count * 4 <= 0xC000, i)
        check(ordinal == i + 1, "CQ ordinal")
        cq.append([addr, count])
    return cq


class Tiler:
    def __init__(self, folder):
        self.lib = Library(folder, "libdpframework")
        self.regmap = None
        old = sys.argv
        try:
            sys.argv = ["check-tpipe.py", str(self.lib.path)]
            self.config = runpy.run_path(str(ROOT / "drivers/yun_camera/check-tpipe.py"))["post_config"]
        finally:
            sys.argv = old
        self.words = {}
        self.fields = {}
        self.config_fields = {}

    def hook(self, cpu, pc, size, data):
        sym = self.lib.plt[pc]
        if sym.name == "fprintf":
            fmt = string(cpu, x(cpu, 1))
            if fmt.startswith("(%d)"):
                self.index = x(cpu, 2)
                self.words[self.index] = x(cpu, 3) & 0xFFFFFFFF
            elif fmt.startswith(" [%s][0x%X]"):
                name = string(cpu, x(cpu, 2))
                mask = x(cpu, 3) & 0xFFFFFFFF
                value = x(cpu, 4) & 0xFFFFFFFF
                self.fields.setdefault(name, []).append((self.index, mask, value))
            result(cpu, 1)
        elif sym.name in ("fwrite", "fputc", "fflush"):
            result(cpu, 1)
        elif sym.name == "__android_log_print":
            part = [string(cpu, x(cpu, i)) if 0x25000 <= x(cpu, i) < 0x50000
                    else x(cpu, i) for i in range(3, 8)]
            if self.collecting:
                for i, name in enumerate(part[:-1]):
                    if not isinstance(name, str) or "." not in name:
                        continue
                    value = next((v for v in part[i + 1:] if type(v) is int and
                                  0x10000 <= v < 0x12000), None)
                    if value is not None:
                        self.config_fields[name.strip()] = value - 0x10000
            else:
                raise ValueError(f"tile generator refused configuration {part}")
            result(cpu)
        else:
            if pc == 0x18F530 and self.regmap is None:
                self.regmap = bytes(cpu.mem_read(x(cpu, 0), 0x4000))
            self.lib.memory(cpu, pc, size, data)

    def input_layout(self):
        self.collecting = True
        cpu = self.lib.emulator(self.hook, 0x1600000)
        for off in range(0, 8192, 4):
            cpu.mem_write(CONFIG + off, u32(0x10000 + off))
        call(cpu, 0xE0084, CONFIG, DESC, WORK, 0x400000, 0, 0, 0, top=0x15FF000,
             limit=16000000)
        return self.config_fields

    def decode(self, cpu, ptr, count):
        self.words.clear()
        self.fields.clear()
        cpu.mem_write(0x930000, self.regmap)
        cpu.mem_write(0x910000, u32(0))
        call(cpu, 0x161448, 0x200000, 0x930000, 1, ptr, 0x910000, count, count)
        check(len(self.words) == count, ("tile words", len(self.words), count))
        return {name: entries[0] for name, entries in self.fields.items()}

    def generate(self, slot, shading, detail, depth=8):
        self.collecting = False
        self.regmap = None
        cpu = self.lib.emulator(self.hook, 0x1600000)
        cpu.mem_write(CONFIG, self.config(depth, 2 + slot))
        for config in (SHADING if shading else {}, DETAIL if detail else {}):
            for off, value in config.items():
                cpu.mem_write(CONFIG + off, u32(value))
        cpu.mem_write(CONFIG + 0x2C4, u32(0))
        rc = call(cpu, 0xE0084, CONFIG, DESC, WORK, 0x400000, 0, 0, 0, top=0x15FF000,
                  limit=16000000)
        total, _, count, n = struct.unpack("<4I", cpu.mem_read(DESC + 8, 16))
        addr = get64(cpu, DESC + 64)
        check(rc == 1 and n == 3 and n * count == total and count <= 256 and
              WORK <= addr <= WORK + 0x400000 - total * 4, "TDR span")
        out = []
        out_end = in_end = 0
        for i in range(n):
            p = addr + i * count * 4
            entries = self.decode(cpu, p, count)
            values = {key: value for key, (_, _, value) in entries.items()}
            check(values["PIX_ID"] == 2 + slot and values["LAST_IRQ"] == 1, "phase or IRQ")
            check(values["CTRL_TILE_LOAD_SIZE"] + 1 == count, "tile length")
            check(values["IMG3O_TILE_OFFSET_ADDR"] == out_end and
                  values["IMG3O_TILE_YSIZE"] == values["IMGI_TILE_YSIZE"] == 1223,
                  "incomplete scanline")
            out_end += values["IMG3O_TILE_XSIZE"] + 1
            start = values["IMGI_TILE_OFFSET_ADDR"]
            end = start + values["IMGI_TILE_XSIZE"] + 1
            check((not i and not start or i and start < in_end) and in_end < end <= 1632 * depth // 8,
                  "bad RAW overlap")
            in_end = end
            if shading:
                check(values["IMGCI_TILE_YSIZE"] == 13 and
                      values["IMGCI_TILE_OFFSET_ADDR"] + values["IMGCI_TILE_XSIZE"] < 1344,
                      "lens shading input overflow")
            out.append(list(struct.unpack(f"<{count}I", cpu.mem_read(p, count * 4))))
        check((out_end, in_end) == (3264, 1632 * depth // 8), "image span")
        return out
