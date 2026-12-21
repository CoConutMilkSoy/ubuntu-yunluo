"""Offline MT6789 tile geometry test. No camera, DMA, or image processing."""

from hashlib import sha256
from io import BytesIO
from pathlib import Path
import struct
import sys

from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm64_const import (
    UC_ARM64_REG_X0,
    UC_ARM64_REG_PC,
    UC_ARM64_REG_LR,
    UC_ARM64_REG_SP,
)

blob = Path(sys.argv[1]).read_bytes()
if (
    sha256(blob).hexdigest()
    != "274976e3d89b82b6a4398557fce5a47c1dd01ff580a48a0468da7f1fea08f7db"
):
    raise ValueError("Unsupported libdpframework.so")
elf = ELFFile(BytesIO(blob))
symbols = elf.get_section_by_name(".dynsym")
plt = {
    0x18BF20 + i * 16: symbols.get_symbol(rel["r_info_sym"])
    for i, rel in enumerate(elf.get_section_by_name(".rela.plt").iter_relocations())
}


def library_call(u, pc, size, data):
    sym = plt[pc]
    if sym["st_value"]:
        u.reg_write(UC_ARM64_REG_PC, sym["st_value"])
        return
    dst, src, n = [u.reg_read(UC_ARM64_REG_X0 + i) for i in range(3)]
    if n > 0x400000:
        raise ValueError(sym.name)
    if sym.name in ("memset", "__memset_chk"):
        buf = bytes([src & 255]) * n
    elif sym.name in ("memmove", "memcpy", "__memcpy_chk"):
        buf = bytes(u.mem_read(src, n))
    else:
        raise RuntimeError(sym.name)
    u.mem_write(dst, buf)
    u.reg_write(UC_ARM64_REG_PC, u.reg_read(UC_ARM64_REG_LR))


post = Path(sys.argv[1]).with_name("libdip_postproc.so").read_bytes()
if (
    sha256(post).hexdigest()
    != "ac5289042a862fbf7cbde608293a777b17bf270de3af707e6b8624ea764bf776"
):
    raise ValueError("Unsupported libdip_postproc.so")


def post_config(depth, phase):
    # Run the field conversion portion of DIP_ISP_PIPE::configTpipeData.
    # These are pipe object offsets, NOT hardware register addresses.
    u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    u.mem_map(0x50000, 0x10000)
    u.mem_write(0x50000, post[0x50000:0x60000])
    pipe, regs, output = 0x100000, 0x110000, 0x120000
    u.mem_map(pipe, 0x30000)
    for reg, addr in [(19, pipe), (21, regs), (26, output), (27, output + 2540)]:
        u.reg_write(UC_ARM64_REG_X0 + reg, addr)
    values = {
        92: 0x12A1,
        96: 6,
        100: 0x1000C9DB,  # RAW, RGB and YUV paths
        124: 0x14500,
        104: 0x100000C,
        132: 9,
        112: 1,
        116: 8,  # IMGI and IMG3O
        128: {8: 8, 10: 9}[depth],
        136: phase | 0x30000010,
        212: 1,
        648: 1632,
        656: 1224,
        664: 1632 * depth // 8,
        4392: 1632,
        4400: 1224,
        4408: 3264,
        4416: 3264,
    }
    for off, v in values.items():
        u.mem_write(pipe + off, struct.pack("<I", v))
    u.emu_start(0x57A2C, 0x58648, count=1500)
    if u.reg_read(UC_ARM64_REG_PC) != 0x58648:
        raise ValueError("Unexpected DIP configuration path")
    # YNR enabled for both planes. SLK2 compensators use the hardware reset
    # value from 0x4250, matching configTpipeData at 0x58b14.
    u.mem_write(output + 1848 + 0x520, struct.pack("<2I", 1, 1))
    u.mem_write(output + 1848 + 0x558, struct.pack("<2I", 2048, 2048))
    return bytes(u.mem_read(output + 1848, 0x5D4))


def generate(depth, phase):
    cfg, desc, work, length = 0x300000, 0x400000, 0x500000, 0x400000
    u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    for start, size in [
        (0, 0x200000),
        (cfg, 4096),
        (desc, 4096),
        (work, length),
        (0x1500000, 0x100000),
    ]:
        u.mem_map(start, size)
    for seg in elf.iter_segments():
        if seg["p_type"] == "PT_LOAD":
            u.mem_write(seg["p_vaddr"], seg.data())
    u.hook_add(UC_HOOK_CODE, library_call, begin=min(plt), end=max(plt))
    # Offsets from tile_fprint_platform_config. These switches describe
    # tile dependencies only. No ISP coefficients are supplied here.
    stride = 1632 * depth // 8
    fields = {
        0: phase,
        4: {8: 8, 10: 9}[depth],
        0x84: 1,
        0xA8: 1,
        0x230: 1,  # OBC
        0x12C: 1,  # DGN
        0xEC: 1,
        0x100: 0,  # IMGI, UNP, WB, PAK
        0x134: 1,
        0x148: 1,
        0x150: 1,  # DM, CCM, GGM
        0x15C: 1,
        0x160: 1,
        0x168: 1,  # G2CX, C42, YNR
        0x18C: 1,
        0x1A0: 1,
        0x1B0: 1,
        0x1B4: 1,
        0x1BC: 1,
        0x1CC: 1,
        0x1A8: 1,
        0x1D0: 1,
        0x200: 1,  # G2C, C42_D2, IMG3O
        0x2C8: 1,
        0x2B4: 1,
        0x2B8: 1,  # TDRSVP, TDRSVP2
        0x2D0: 2,  # IRQ on each tile
        0x2D4: 1632,
        0x2D8: 1224,
        0x31C: stride,
        0x3C8: 3264,
        0x3D4: 3263,
        0x3D8: 1223,
    }
    config = post_config(depth, phase)
    for k, v in fields.items():
        if struct.unpack_from("<I", config, k)[0] != v:
            raise ValueError(hex(k))
    u.mem_write(cfg, config)
    u.mem_write(cfg + 0x2C4, bytes(4))  # Disable Android logging in the offline test.
    for i, v in enumerate((cfg, desc, work, length, 0, 0, 0)):
        u.reg_write(UC_ARM64_REG_X0 + i, v)
    u.reg_write(UC_ARM64_REG_SP, 0x15FF000)
    u.reg_write(UC_ARM64_REG_LR, 0x200000)
    u.emu_start(0xE0084, 0x200000, count=10000000)
    if u.reg_read(UC_ARM64_REG_PC) != 0x200000 or u.reg_read(UC_ARM64_REG_X0) != 1:
        raise RuntimeError("tile_main_platform failed")
    header = u.mem_read(desc, 72)
    total, _, words, count = struct.unpack_from("<4I", header, 8)
    ptr = struct.unpack_from("<Q", header, 64)[0]
    if (total, words, count) != (
        102,
        34,
        3,
    ) or not work <= ptr <= work + length - 4 * total:
        raise ValueError("Unexpected TPIPE descriptor")
    tdr = bytes(u.mem_read(ptr, 4 * total))
    check(tdr, stride)
    return tdr


def check(tdr, stride):
    out_end = in_end = 0
    for i, t in enumerate(struct.iter_unpack("<34I", tdr)):
        out, osize, _, src, isize = t[15:20]
        if osize >> 16 != 1223 or isize >> 16 != 1223 or not (t[0] & 32):
            raise ValueError("Height or IRQ flag")
        if out != out_end or (not i and src) or (i and src >= in_end):
            raise ValueError("Unexpected tile boundary")
        out_end = out + (osize & 65535) + 1
        nxt = src + (isize & 65535) + 1
        if not in_end < nxt <= stride or out_end > 3264:
            raise ValueError("Invalid DMA span")
        in_end = nxt
    if (out_end, in_end) != (3264, stride):
        raise ValueError("Incomplete scanline")


if __name__ == "__main__":
    for depth in (8, 10):
        for phase in range(4):
            data = generate(depth, phase)
            print(
                f"RAW{depth} phase={phase} 3 tiles {len(data)} bytes {sha256(data).hexdigest()[:16]}"
            )
