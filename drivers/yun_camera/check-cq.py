"""Validate the MT6789 DIP CQ initializer and all module encodings offline."""

from hashlib import sha256
from pathlib import Path
from struct import pack, unpack_from
import sys
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM
from unicorn.arm64_const import (
    UC_ARM64_REG_X0,
    UC_ARM64_REG_SP,
    UC_ARM64_REG_FP,
    UC_ARM64_REG_PC,
)

vendor = Path(sys.argv[1])
post = (vendor / "libdip_postproc.so").read_bytes()
drv = (vendor / "libdip_drv.so").read_bytes()
if (
    sha256(post).hexdigest()
    != "ac5289042a862fbf7cbde608293a777b17bf270de3af707e6b8624ea764bf776"
    or sha256(drv).hexdigest()
    != "d9e2fca62352711db6eb463b3e38dc2a3e5e886b5a6aed79eb6da8440c400227"
):
    raise ValueError("Unsupported vendor revision")

u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
u.mem_map(0x10000, 4096)  # cqDelModule loads the logging pointer from the GOT.
u.mem_map(0x5000, 0x3000)
u.mem_write(0x5000, drv[0x5000:0x8000])
u.mem_map(0x74000, 4096)
u.mem_write(0x74000, post[0x74000:0x75000])
obj, cq, fp = 0x100000, 0x101000, 0x103000
u.mem_map(obj, 0x3000)
u.reg_write(UC_ARM64_REG_FP, fp)
u.reg_write(UC_ARM64_REG_SP, fp - 1024)


def x(n, v):
    u.reg_write(UC_ARM64_REG_X0 + n, v)


def run(start, end):
    u.emu_start(start, end, count=3000)
    if u.reg_read(UC_ARM64_REG_PC) != end:
        raise RuntimeError(hex(start))


# DipRingBufferImp::init. Use guard bytes to catch any missing stores.
u.mem_write(fp - 112, pack("<Q", obj))
u.mem_write(obj + 16, pack("<Q", cq))
u.mem_write(cq, b"\xa5" * 1216)
x(11, cq)
x(9, 0)
run(0x74420, 0x74498)
noop = 0x04004184
tail = pack("<II", 0x1C000000, 0) + b"\xa5" * 8
if bytes(u.mem_read(cq, 1216)) != pack("<II", noop, 0) * 150 + tail:
    raise ValueError("Unexpected CQ initializer")

# VirDipDrvImp::cqAddModule and cqDelModule, only the descriptor stores.
# This base is synthetic, never a device address.
base = 0x12340000
u.mem_write(obj + 64, pack("<Q", base))
u.mem_write(obj + 80, pack("<Q", cq))
x(21, obj)
for idx in range(150):
    off, n = unpack_from("<II", drv, 0x57BC + 12 * idx)
    if off % 4 or not 1 <= n <= 1024 or off + 4 * n > 0xC000:
        raise ValueError(idx)
    reg = 0x21000 + off
    cmd = ((reg >> 16) << 29) | ((n - 1) << 16) | (reg & 65535)
    addr = cq + idx * 8
    x(19, idx)
    run(0x7D58, 0x7DB8)
    if u.mem_read(addr, 8) != pack("<II", cmd, base + off):
        raise ValueError(("add", idx))
    x(20, idx)
    run(0x7ED4, 0x7EF8)
    if u.mem_read(addr, 8) != pack("<II", noop, base + off):
        raise ValueError(("delete", idx))
if u.mem_read(cq + 1200, 16) != tail:
    raise ValueError("CQ tail overwritten")
print("150 CQ modules, 1208 bytes, terminator 0x1c000000/0")
