# SPDX-License-Identifier: GPL-3.0-only
"""Trace the ISP6s manager/address pairs before they reach an Android device."""
from collections import defaultdict
import re
import struct

from unicorn import UC_HOOK_CODE
from unicorn.arm64_const import UC_ARM64_REG_PC

from firmware import call, check, get32, get64, result, set_x, string, u32, u64, x

# Objects carry one vector of {register offset, value} per hardware instance.
# P1 has multiple RAW instances. P2 can re-use these managers at another index.
INSTANCES = {
    "BPC": {"P1": [0, 1, 2], "P2": [3]},
    "OBC": {"P1": [0, 1, 2], "P2": [3]},
    "CCM": {"P1": [0, 1, 2], "P2": [3, 4, 5]},
    "GGM": {"P1": [0, 1, 2], "P2": [3, 4, 5]},
    "G2C": {"P1": [0, 1, 2], "P2": [3]},
    "SLK": {"P1": [0], "P2": [1, 2, 3, 4, 5, 6], "mfb": [7]},
    "MIX": {"P2": [0, 1, 2]},
    "NDG": {"P2": [0, 1]},
}
for name in ("DGN", "DM", "FLC", "HLR", "LSC", "LTM", "WB"):
    INSTANCES[name] = {"P1": [0], "P2": [1]}


def ranges(offsets):
    spans = []
    for addr in sorted(set(offsets)):
        if spans and addr == spans[-1][1] + 4:
            spans[-1][1] = addr
        else:
            spans.append([addr, addr])
    return [f"{a:#x}-{b:#x}" if a != b else f"{a:#x}" for a, b in spans]


class Managers:
    def __init__(self, library):
        self.lib = library
        self.methods = defaultdict(dict)
        for signature, (addr, _) in library.functions.items():
            match = re.search(r"ISP_MGR_(\w+)::(\w+)(?:<NSIspTuning::ISP_NVRAM_(\w+)_T>)?\(",
                              signature)
            if match:
                name, method, template = match.groups()
                self.methods[name][method + ("_" + template if template else "")] = addr
        self.heap = 0x500000
        self.info, self.regs, self.src = 0x700000, 0x800000, 0x880000
        self.vtable, self.tuning = 0x900000, 0x920000
        self.addresses = {}
        self.writes, self.commands = [], []
        cpu = self.cpu = library.emulator(self.hook)
        # The virtual calls terminate at the register sink and debug logger.
        # No hardware, file descriptors, Android services or ION devices.
        for i in range(160):
            cpu.mem_write(self.vtable + i * 8, u64(0x910000 + i * 4))
        cpu.hook_add(UC_HOOK_CODE, self.virtual, begin=0x910000, end=0x910280)
        cpu.mem_write(self.tuning, u64(self.vtable))
        cpu.mem_write(self.info + 352, struct.pack("<3I", 770, 512, 888))
        for name, methods in sorted(self.methods.items()):
            if "getInstance" not in methods:
                continue
            addr = call(cpu, methods["getInstance"], 0)
            check(0x500000 <= addr < 0x520000, f"bad constructor {name}")
            self.addresses[name] = addr
            cpu.mem_write(addr, u64(self.vtable))
        self.reset = bytes(cpu.mem_read(0x500000, 0x20000))

    def write_regs(self, ptr, count):
        check(count <= 2048, "too many coefficients")
        for off, value in struct.iter_unpack("<II", self.cpu.mem_read(ptr, count * 8)):
            # Some vectors, e.g. DM and COLOR, contain unused address slots.
            if off not in (0, 0xFFFFFFFF):
                check(off < 0xC000 and off % 4 == 0, f"invalid offset {off:#x}")
                self.writes.append((off, value))

    def virtual(self, cpu, pc, size, data):
        method = (pc - 0x910000) // 4
        if x(cpu, 0) == self.tuning:
            a, b = x(cpu, 1), x(cpu, 2)
            if method == 12:
                self.write_regs(a, b)
            elif method in (4, 5, 6, 7, 13, 14) and a < 0xC000:
                self.commands.append((method, a, b & 0xFFFFFFFF))
        # A freshly booted statistics sink has no prior AF result.
        result(cpu, 0 if method == 15 else 1)

    def hook(self, cpu, pc, size, data):
        symbol = self.lib.plt[pc]
        a, b, c = (x(cpu, i) for i in range(3))
        other = re.search("ISP_MGR_([A-Z0-9_]+)11getInstance", symbol.name)
        if other and other[1] in self.addresses:
            result(cpu, self.addresses[other[1]])
        elif pc == 0x132A30:  # call_once constructs the singleton
            set_x(cpu, 0, b)
            cpu.reg_write(UC_ARM64_REG_PC, c)
        elif pc == 0x1329F0:
            result(cpu, self.heap)
            self.heap += (a + 255) & ~255
        elif pc == 0x133290:
            default = string(cpu, c).encode() if c else b""
            cpu.mem_write(b, default + b"\0")
            result(cpu, len(default))
        elif pc in (0x134790, 0x134970, 0x134A20):
            check(x(cpu, 3) == self.regs, "unexpected ISP destination")
            self.write_regs(b, c)
            result(cpu, 1)
        elif pc in (0x134A10, 0x132BE0):
            result(cpu, self.tuning)
        elif pc in (0x132AC0, 0x132A60, 0x132A70, 0x133470, 0x133910, 0x134780,
                    0x134900, 0x134910, 0x134980, 0x132F30, 0x132F40):
            # No debug properties, trace, threads or BPCI external buffer.
            result(cpu)
        elif symbol.name in ("pthread_mutex_lock", "pthread_mutex_unlock", "__cxa_atexit",
                              "pthread_mutex_init", "pthread_mutex_destroy", "__cxa_guard_release"):
            result(cpu)
        elif symbol.name == "__cxa_guard_acquire":
            result(cpu, 1)
        else:
            self.lib.memory(cpu, pc, size, data)

    def put(self, name, i, inputs):
        for group, data in inputs.items():
            check(len(data) < 0x10000, group)
            self.cpu.mem_write(self.src, data)
            call(self.cpu, self.methods[name]["put_" + group], self.addresses[name], i, self.src)

    def offsets(self, name, i, group, count):
        """Tag each NVRAM word separately to detect omissions and reordering."""
        cpu, obj = self.cpu, self.addresses[name]
        cpu.mem_write(0x500000, self.reset)
        self.put(name, i, {group: b"".join(u32(0x5A000000 + j) for j in range(count))})
        n = get32(cpu, obj + 24)
        ptr = get64(cpu, obj + 16) + i * n * 8
        mapping = [None] * count
        for offset, value in struct.iter_unpack("<II", cpu.mem_read(ptr, 8 * n)):
            index = value - 0x5A000000
            if offset and 0 <= index < count:
                check(offset % 4 == 0 and offset < 0xC000, f"{name} offset")
                mapping[index] = offset
        return mapping

    def run(self, name, method, i=0, enabled=True, inputs=None, gains=(770, 512, 888)):
        cpu, obj = self.cpu, self.addresses[name]
        cpu.mem_write(0x500000, self.reset)
        cpu.mem_write(self.regs, bytes(0x20000))
        cpu.mem_write(self.info + 352, struct.pack("<3I", *gains))
        if method != "apply" and name != "LTMS":
            cpu.mem_write(obj + 40 + i * 4, u32(int(enabled)))
        if name == "BPC":
            for off in (56, 72):
                cpu.mem_write(obj + off + i * 4, u32(int(enabled)))
        if name == "CNR":
            for off in (44, 48):
                cpu.mem_write(obj + off, u32(int(enabled)))
        if name == "AF_STAT_CONFIG":
            cpu.mem_write(obj + 84, u32(int(enabled)))
        if name == "PDO_CONFIG":
            cpu.mem_write(obj + 60, u32(3 if enabled else 0))
        self.commands.clear()
        self.writes.clear()
        self.put(name, i, inputs or {})
        if method == "apply_P1":
            args = [obj, i, self.info, self.tuning, 0]
        elif method == "apply":
            if name in ("CAMCTL", "DIPCTL"):
                args = [obj, self.info, self.tuning if name == "CAMCTL" else self.regs, 0]
            else:
                args = [obj, self.tuning, 0x940000 if name in ("PDO_CONFIG", "AF_STAT_CONFIG") else 0, 0]
        elif name == "SLK":
            args = [obj, i, self.info, 0, self.regs]
        else:
            args = [obj, i, self.info, self.regs, self.regs + 0x10000]
        rc = call(cpu, self.methods[name][method], *args)
        top = {i: get32(cpu, self.regs + i) for i in range(0x1010, 0x102C, 4)}
        top.update({i * 4: get32(cpu, self.addresses["CAMCTL"] + 44 + i * 8)
                    for i in range(4)})
        return rc, dict(self.writes), {k: v for k, v in top.items() if v}

    def report(self, sensor):
        report = {}
        for name, obj in self.addresses.items():
            self.cpu.mem_write(0x500000, self.reset)
            count = get32(self.cpu, obj + 24)
            vector = get64(self.cpu, obj + 16)
            instances = max(1, get32(self.cpu, obj + 32))
            info = {"layout": [], "apply": [], "inputs": []}
            for i in range(instances):
                buf = self.cpu.mem_read(vector + i * count * 8, count * 8)
                info["layout"].append(ranges(off for off, _ in struct.iter_unpack("<II", buf)
                                              if off not in (0, 0xFFFFFFFF)))
            for method, entry in sorted(self.methods[name].items()):
                if method.startswith("put_"):
                    info["inputs"].append(method[4:])
                if not method.startswith("apply"):
                    continue
                stage = method.removeprefix("apply_")
                for idx in INSTANCES.get(name, {}).get(stage, [0]):
                    inputs = {}
                    for key in ("BPC_BPC", "BPC_CT", "BPC_PDC", "CNR_CNR", "CNR_CCR", "CNR_ABF"):
                        if key.startswith(name + "_"):
                            inputs[key] = sensor.preview(key)[0]
                    rc, writes, top = self.run(name, method, idx, inputs=inputs)
                    info["apply"].append({
                        "method": method, "instance": idx, "entry": hex(entry), "return": rc,
                        "registers": ranges(writes), "count": len(writes),
                        "enable": {hex(k): hex(v) for k, v in top.items()},
                        "tuning_calls": self.commands.copy(),
                    })
            report[name] = info
        return report
