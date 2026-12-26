# SPDX-License-Identifier: GPL-3.0-only
"""Recover bit positions by tagging each input bit across independent probes."""
from collections import Counter
import random
from unicorn.arm64_const import UC_ARM64_REG_PC

from firmware import call, check, result, string, u32, x


def probes(size):
    # Bit k of the j-th input has the j-th binary digit of (k+1). Reassemble
    # the input position of every output bit; zero denotes a constant.
    bits = size * 8
    for digit in range(bits.bit_length()):
        row = bytearray(size)
        for bit in range(bits):
            if (bit + 1) & (1 << digit):
                row[bit // 8] |= 1 << (bit % 8)
        yield bytes(row)


class Interpolation:
    def __init__(self, library):
        self.lib = library
        self.cpu = library.emulator(self.hook)
        self.cpu.mem_write(0x1462AC, u32(1))
        self.logs = []
        self.funcs = {}
        for signature, (addr, length) in library.functions.items():
            name = signature.split("(")[0]
            if length == 4 or not (name.startswith("Smooth_") or name in
                                    ("SmoothYNR_LCE_SW", "SmoothFSWNR", "SmoothNR2",
                                     "SmoothSWHFG", "SmoothSWCCR")):
                continue
            key = name.removeprefix("Smooth").lstrip("_")
            self.funcs[key] = (addr, signature.count(" const&") >= 4)

    def hook(self, cpu, pc, size, data):
        if pc == 0x132A70:
            fmt = string(cpu, x(cpu, 2))
            if fmt.startswith("[L,S,U]"):
                self.logs.append((fmt[7:].split()[0], x(cpu, 3) & 0xFFFFFFFF))
            elif fmt.startswith("%s = %d, %d, %d"):
                self.logs.append((string(cpu, x(cpu, 3)), x(cpu, 4) & 0xFFFFFFFF))
            result(cpu)
        elif pc == 0x132A80:
            cpu.mem_write(x(cpu, 1), u32(1))
            result(cpu)
        elif pc in (0x132A60, 0x134780):
            result(cpu, 1)
        elif self.lib.plt[pc].name == "pow" and self.logs:
            # MSF emits its complete input structure before converting it to
            # hardware parameters. Stop at that boundary, not in libm.
            cpu.reg_write(UC_ARM64_REG_PC, 0x3F0000)
        else:
            self.lib.memory(cpu, pc, size, data)

    def read(self, key, data):
        address, four = self.funcs[key]
        src, other, dest = 0x500000, 0x510000, 0x520000
        self.cpu.mem_write(src, data)
        self.cpu.mem_write(other, bytes(4096))
        self.cpu.mem_write(dest, bytes(4096))
        args = [150, 200, 100]
        if four:
            args.extend([0, 0, src, src, src, src])
        else:
            args.extend([src, src])
        if key == "MSF_SW":
            args.extend([dest, 0x530000, 0x540000, 0, 0, 0, 0])
        elif key == "MSYUV_SW":
            args.extend([other] * 5)
            args.extend(dest + i * 0x10000 for i in range(9))
            args.extend([0, 0, 0, 0x5E0000])
        else:
            args.append(dest)
        self.logs.clear()
        call(self.cpu, address, *args, stop=0x3F0000)
        return list(self.logs)

    def decode(self, key):
        size = 1024
        all_ones = self.read(key, b"\xff" * size)
        if not all_ones:
            return {}
        runs = [self.read(key, data) for data in probes(size)]
        tests = []
        for seed in (17, 18, 29):
            data = random.Random(seed).randbytes(size)
            tests.append((int.from_bytes(data, "little"), self.read(key, data)))
        names = Counter()
        fields = {}
        for i, (name, mask) in enumerate(all_ones):
            names[name] += 1
            if names[name] > 1:
                name += f"_{names[name]}"
            width = mask.bit_length()
            check(width and mask == (1 << width) - 1, (key, name, mask))
            positions = [sum(((run[i][1] >> bit) & 1) << d
                             for d, run in enumerate(runs)) - 1 for bit in range(width)]
            pos = positions[0]
            check(pos >= 0 and positions == list(range(pos, pos + width)), (name, positions))
            for bits, logs in tests:
                check(logs[i][1] == ((bits >> pos) & mask), (key, name, pos, width))
            fields[name] = [pos // 32, pos % 32, width]
        return fields
