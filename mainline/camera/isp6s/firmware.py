# SPDX-License-Identifier: GPL-3.0-only
"""Bounded offline probes of the OS1.0.8.0.ULYCNXM ARM64 ISP libraries."""
from hashlib import sha256
from io import BytesIO
from pathlib import Path
import struct
import subprocess

from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM64, UC_HOOK_CODE, UC_MODE_ARM
from unicorn.arm64_const import UC_ARM64_REG_LR, UC_ARM64_REG_PC, UC_ARM64_REG_SP, UC_ARM64_REG_X0

DIGESTS = {
    "libcamera.custom.pd_buf_mgr": "cfade3baaf40d260590501a9046d27d8ce1011a4046f664c2ddd25474dbde916",
    "libaaa_ltmx": "b51a5c675cfdd4a2836212264645f4796a5c334d6b5bb086fc21091e04f3f86b",
    "lib3a.ae.core": "d39c1a68eb2de956a96658374299131c0868f7c66fa7aa70e1b6ad24c2720919",
    "libcam.hal3a.v3.ae": "5e546f746f519144cda2b121bbaad03d005c44d7e2e2be634c9465322fe5164f",
    "libcam.isptuning": "c6fd772e8bcfb95f005ed19d27e2d6fae88878616c60f6d37c7bf0e66451bcca",
    "libcamalgo.ispfeature": "1f79a996917fda92d6b199c008543954ca956038f0768e7cc528c452f0ad4724",
    "libcamalgo.lsc": "091de99d1548e343408e34a46cd0da5795147d2a82214c24ffb82dbb8c1934bd",
    "libcam.hal3a.v3.lsctbl.50": "467e7ff324fa150661582ed80e263882e7a3fcfe8ff468fbac0d2e65b573fc29",
    "libcameracustom": "408b2bcb886c10a5ed76f815ef8d0cd2313e53813a916dbd7ff5d301afbbf102",
    "libdip_drv": "d9e2fca62352711db6eb463b3e38dc2a3e5e886b5a6aed79eb6da8440c400227",
    "libdpframework": "274976e3d89b82b6a4398557fce5a47c1dd01ff580a48a0468da7f1fea08f7db",
    "libdip_postproc": "ac5289042a862fbf7cbde608293a777b17bf270de3af707e6b8624ea764bf776",
    "libmtkcam_mapping_mgr": "aa7dd3ae6309c145147a08639ceec91a57aaceef04012cee9c75fa4befd9a2e6",
    "libimageio_plat_drv": "ab8fd9bb8bdbb2313ce8d5744fd8b23f7897c4df6fb8e29a8349bcf2950fc3b4",
    "libcamdrv_twin": "61f67daea2eb6ccd8bb9dbf074b82053fdd9c9abe5cd5e47adcc5e6b3424f935",
    "gc08a3_mipi_raw_IdxMgr": "855ca8f7906da7071122344fce735c149618630c836c93514f812eb91da64389",
    "hi846_mipi_raw_IdxMgr": "ccde372865990b114b65dee8c80be7b28e42601b7c61b393c37c9f6888777c03",
    "gc08a3_mipi_raw_tuning": "8c67b63b3b322221d306e6507da3fff9b5ad31addf715e2011f00f7ae54d738e",
    "hi846_mipi_raw_tuning": "3849f85fa691be2cd728069797fe01fd52c03446fd4698959e1a9ecc21a5c5d5",
}


def check(condition, error):
    if not condition:
        raise ValueError(error)


def u32(value):
    return struct.pack("<I", value)


def u64(value):
    return struct.pack("<Q", value)


def get32(cpu, address):
    return int.from_bytes(cpu.mem_read(address, 4), "little")


def get64(cpu, address):
    return int.from_bytes(cpu.mem_read(address, 8), "little")


def string(cpu, address):
    return bytes(cpu.mem_read(address, 256)).split(b"\0")[0].decode("ascii")


def x(cpu, index):
    return cpu.reg_read(UC_ARM64_REG_X0 + index)


def set_x(cpu, index, value):
    cpu.reg_write(UC_ARM64_REG_X0 + index, value)


def result(cpu, value=0):
    set_x(cpu, 0, value)
    cpu.reg_write(UC_ARM64_REG_PC, cpu.reg_read(UC_ARM64_REG_LR))


def call(cpu, address, *args, top=0x9F0000, stop=0x3F0000, limit=4000000):
    for index, arg in enumerate(args):
        if index < 8:
            set_x(cpu, index, arg)
        else:
            cpu.mem_write(top + (index - 8) * 8, u64(arg))
    cpu.reg_write(UC_ARM64_REG_SP, top)
    cpu.reg_write(UC_ARM64_REG_LR, stop)
    cpu.emu_start(address, stop, count=limit)
    check(cpu.reg_read(UC_ARM64_REG_PC) == stop, f"Unexpected return from {address:#x}")
    return x(cpu, 0)


class Library:
    def __init__(self, folder, name):
        self.path = Path(folder) / (name + ".so")
        self.raw = self.path.read_bytes()
        check(sha256(self.raw).hexdigest() == DIGESTS[name], f"Unexpected {self.path}")
        self.elf = elf = ELFFile(BytesIO(self.raw))
        symbols = elf.get_section_by_name(".dynsym")
        funcs = [s for s in symbols.iter_symbols()
                 if s["st_value"] and s["st_info"]["type"] == "STT_FUNC"]
        demangled = subprocess.check_output(
            ["c++filt"], input="\n".join(s.name for s in funcs), text=True
        ).splitlines()
        self.functions = {name: (s["st_value"], s["st_size"])
                          for name, s in zip(demangled, funcs, strict=True)}
        self.objects = {s.name: (s["st_value"], s["st_size"]) for s in symbols.iter_symbols()
                        if s["st_info"]["type"] == "STT_OBJECT" and s["st_size"]}
        start = elf.get_section_by_name(".plt")["sh_addr"] + 32
        self.plt = {start + i * 16: symbols.get_symbol(r["r_info_sym"])
                    for i, r in enumerate(elf.get_section_by_name(".rela.plt").iter_relocations())}

    def emulator(self, hook=None, length=0xA00000):
        cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        cpu.mem_map(0, length)
        for seg in self.elf.iter_segments():
            if seg["p_type"] == "PT_LOAD":
                cpu.mem_write(seg["p_vaddr"], seg.data())
        cpu.hook_add(UC_HOOK_CODE, hook or self.memory, begin=min(self.plt), end=max(self.plt))
        return cpu

    def packed_rela(self):
        """Iterate Android APS2 dynamic RELA entries (offset, type, symbol, addend)."""
        data = iter(self.elf.get_section_by_name(".rela.dyn").data())

        def sleb():
            value = 0
            for shift in range(0, 64, 7):
                b = next(data)
                value |= (b & 127) << shift
                if b < 128:
                    return value - (1 << (shift + 7)) if b & 64 else value
            raise ValueError("invalid APS2 integer")

        check(bytes(next(data) for _ in range(4)) == b"APS2", "expected Android packed RELA")
        symbols = self.elf.get_section_by_name(".dynsym")
        count, offset, addend = sleb(), sleb(), 0
        while count:
            n, flags = sleb(), sleb()
            check(0 < n <= count and 0 <= flags < 16, "invalid APS2 group")
            count -= n
            if flags & 2:
                step = sleb()
            if flags & 1:
                info = sleb()
            if not flags & 8:
                addend = 0
            elif flags & 4:
                addend += sleb()
            for _ in range(n):
                offset += step if flags & 2 else sleb()
                if not flags & 1:
                    info = sleb()
                if flags & 8 and not flags & 4:
                    addend += sleb()
                yield offset, info & 0xffffffff, symbols.get_symbol(info >> 32).name, addend

    def memory(self, cpu, pc, size, data):
        sym = self.plt[pc]
        dst, src, length = [x(cpu, i) for i in range(3)]
        if sym["st_value"]:
            cpu.reg_write(UC_ARM64_REG_PC, sym["st_value"])
        elif sym.name in ("memcpy", "memmove", "__memcpy_chk", "__memmove_chk"):
            check(length <= 0x400000, "oversized copy")
            cpu.mem_write(dst, bytes(cpu.mem_read(src, length)))
            result(cpu, dst)
        elif sym.name in ("memset", "__memset_chk"):
            check(length <= 0x400000, "oversized memset")
            cpu.mem_write(dst, bytes([src & 255]) * length)
            result(cpu, dst)
        else:
            raise ValueError(f"Unexpected call {sym.name} at {cpu.reg_read(UC_ARM64_REG_LR):#x}")
