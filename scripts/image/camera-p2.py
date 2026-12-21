"""Offline ISP6s P2 fixed-record check. No frame or device access."""

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm64_const import (
    UC_ARM64_REG_X0,
    UC_ARM64_REG_X1,
    UC_ARM64_REG_X2,
    UC_ARM64_REG_X20,
    UC_ARM64_REG_D0,
    UC_ARM64_REG_SP,
    UC_ARM64_REG_LR,
    UC_ARM64_REG_PC,
)
from hashlib import sha256
import json, runpy
import struct, sys
from pathlib import Path

vendor = Path(sys.argv[1])
lib = (vendor / "libcam.isptuning.so").read_bytes()
custom = (vendor / "libcameracustom.camera.isp.so").read_bytes()
if (
    sha256(lib).hexdigest()
    != "c6fd772e8bcfb95f005ed19d27e2d6fae88878616c60f6d37c7bf0e66451bcca"
    or sha256(custom).hexdigest()
    != "92eb765de6fab25de5d40ea0b8251630e8fc4c41aeecb3d26cf0a4e8612032f9"
):
    raise ValueError("Unsupported tuning library revision")
obj, src, info, regs = 0x200000, 0x210000, 0x220000, 0x230000


def hsbc():
    # userSetting_HSBC: center entries give hue 0, saturation 1,
    # brightness 0, contrast 1. The only math import is sincos(0).
    u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    u.mem_map(0, 0x40000)
    u.mem_write(0, custom)
    u.mem_write(0x20000, struct.pack("<5I", 1, 1, 1, 1, 1))
    u.reg_write(UC_ARM64_REG_X1, 0x20000)
    u.reg_write(UC_ARM64_REG_X2, 0x21000)
    u.reg_write(UC_ARM64_REG_SP, 0x3F000)
    u.reg_write(UC_ARM64_REG_LR, 0x30000)
    u.emu_start(0xD890, 0x12930, count=5000)
    if u.reg_read(UC_ARM64_REG_PC) != 0x12930 or u.reg_read(UC_ARM64_REG_D0) != 0:
        raise ValueError("Unexpected hue")
    for i, v in enumerate((0.0, 1.0)):
        u.mem_write(u.reg_read(UC_ARM64_REG_X0 + i), struct.pack("<d", v))
    u.emu_start(0xD958, 0x30000, count=5000)
    if u.reg_read(UC_ARM64_REG_PC) != 0x30000:
        raise ValueError("HSBC failed")
    return bytes(u.mem_read(0x21000, 24))


def manager(ctor, idx, puts, apply, end, gain, base, count):
    # Run the original constructor, put<T> and apply_P2 up to debug logging.
    # x1 is the hardware instance within the manager, not a sensor id.
    writes = {}
    u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    u.mem_map(0, 0x150000)
    u.mem_write(0, lib)
    u.mem_map(obj, 0x50000)

    def call(begin, stop, *args):
        for i, v in enumerate(args):
            u.reg_write(UC_ARM64_REG_X0 + i, v)
        u.reg_write(UC_ARM64_REG_LR, stop)
        u.reg_write(UC_ARM64_REG_SP, 0x24FF00)
        u.emu_start(begin, stop, count=200000)
        if u.reg_read(UC_ARM64_REG_PC) != stop:
            raise ValueError(hex(u.reg_read(UC_ARM64_REG_PC)))

    def hook(u, p, s, d):
        a, b, c, d = [u.reg_read(UC_ARM64_REG_X0 + i) for i in range(4)]
        if p == 0x133290:
            if bytes(u.mem_read(c, 2)) != b"0\x00":
                raise ValueError("Unexpected property default")
            u.mem_write(b, b"0\x00")
        elif p == 0x134780:
            u.reg_write(UC_ARM64_REG_X0, 0)
        elif p == 0x132B60:
            u.mem_write(a, bytes([b]) * c)
        elif p == 0x134790:
            for off, val in struct.iter_unpack("<II", u.mem_read(b, c * 8)):
                # Empty pairs in DM are unused slots, never write offset zero.
                if off == val == 0 and base == 0x25C0:
                    continue
                if (
                    d != regs
                    or off % 4
                    or not base <= off < base + count * 4
                    or off in writes
                ):
                    raise ValueError((hex(off), hex(val)))
                writes[off] = val
                u.mem_write(d + off, struct.pack("<I", val))
        else:
            raise ValueError(hex(p))
        u.reg_write(UC_ARM64_REG_PC, u.reg_read(UC_ARM64_REG_LR))

    u.hook_add(UC_HOOK_CODE, hook, begin=0x132900, end=0x134FFF)
    u.reg_write(UC_ARM64_REG_X20, info)
    call(*ctor, obj, 0) if isinstance(ctor, tuple) else call(ctor, 0x149000, obj, 0)
    u.mem_write(info + 352, gain)
    u.mem_write(obj + 40 + idx * 4, struct.pack("<I", 1))
    for pc, data in puts:
        u.mem_write(src, data)
        call(pc, 0x149000, obj, idx, src)
    call(apply, end, obj, idx, info, regs)

    if not writes:
        raise ValueError("Missing ISP register values")
    return [[k, v] for k, v in sorted(writes.items())]


def profile(sensor, digest, ae, awb, ccm, gma, obc, pline, dm):
    b = (vendor / f"{sensor}_mipi_raw_tuning.so").read_bytes()
    if sha256(b).hexdigest() != digest:
        raise ValueError(sensor)
    ynr, lut = {"gc08a3": (0xAA494, 0xA7014), "hi846": (0x85C24, 0x83924)}[sensor]
    # First table entries for register validation only. No auto-selection.
    gain = b[awb + 332 :][:12]
    modules = {
        "G2CX": (
            (0xC477C, 0xC47F4),
            0,
            [(0xC4590, hsbc())],
            0xC46D0,
            0xC4730,
            0x4180,
            13,
        ),
        "WB": ((0xBEBD0, 0xBEC4C), 1, [], 0xBEA30, 0xBEB28, 0x2380, 3),
        "OBC": (
            0xB8838,
            3,
            [(0xB7990, b[obc : obc + 76])],
            0xB83F4,
            0xB877C,
            0x2200,
            28,
        ),
        "DM": (0xD2F3C, 1, [(0xD28CC, b[dm : dm + 96])], 0xD2D70, 0xD2E58, 0x25C0, 26),
        "YNR": (
            0xC67FC,
            0,
            [(0xC54E8, b[ynr : ynr + 208]), (0xC5430, b[lut : lut + 1024])],
            0xC5AD8,
            0xC5BD0,
            0x4300,
            333,
        ),
        "CCM": (
            0xD22A4,
            3,
            [(0xD1B34, b[ccm + 16 : ccm + 40])],
            0xD1EFC,
            0xD205C,
            0x3040,
            9,
        ),
        "GGM": (
            0xC35A8,
            3,
            [(0xC306C, b[gma : gma + 768])],
            0xC33D0,
            0xC34CC,
            0x30C0,
            194,
        ),
        "G2C": (0xC411C, 3, [], 0xC3EF8, 0xC403C, 0x6180, 6),
    }
    result = {
        name: manager(*args[:5], gain, *args[5:]) for name, args in modules.items()
    }
    presets = []
    for i in range(6):
        gain = b[awb + 332 + i * 12 : awb + 344 + i * 12]
        preset = {}
        for name in ("OBC", "WB"):
            args = modules[name]
            preset[name] = manager(*args[:5], gain, *args[5:])
        presets.append(preset)
    return {"sensor": sensor, "sha256": digest, "modules": result, "presets": presets}


sensors = runpy.run_path(str(Path(__file__).with_name("camera-tuning.py")))["SENSORS"]
print(json.dumps([profile(*s) for s in sensors], separators=(",", ":")))
