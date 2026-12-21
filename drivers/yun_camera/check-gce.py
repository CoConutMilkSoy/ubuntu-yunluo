"""Round-trip a non-streaming ISP job through MT6789 MDP/GCE."""

import ctypes as C
import fcntl
import mmap
import struct

# mdp_def_ex.h, mdp_engine_mt6789.h. IDs 12 and 13 are DIP_A0 and DIP_A1.
registers = [(12, 0x3E8), (12, 0x418), (13, 0xA0), (13, 0x12C)]
meta = C.create_string_buffer(struct.pack("<BxHH2xII", 14, 0, 0, 0, 0))  # NOP
hw = C.create_string_buffer(
    b"".join(struct.pack("<HH", off, eng) for eng, off in registers)
)
result = (C.c_uint32 * len(registers))()
job = bytearray(336)
struct.pack_into("<QIIQ", job, 0, C.addressof(meta), 1, 0, 1 << 4)
struct.pack_into("<I4xQ", job, 48, len(registers), C.addressof(hw))

with open("/dev/camera-dip", "r+b", buffering=0) as dip, open(
    "/dev/mtk_mdp", "r+b", buffering=0
) as mdp:
    with mmap.mmap(dip.fileno(), 0xC000, prot=mmap.PROT_READ, offset=0x15021000) as reg:
        expected = [
            struct.unpack_from("<I", reg, (eng - 12) * 4096 + off)[0]
            for eng, off in registers
        ]
        if not all(expected):
            raise RuntimeError("Unexpected DIP initial state")
        fcntl.ioctl(mdp, 0x41507814, job)
        cookie = struct.unpack_from("<Q", job, 64)[0]
        print("submitted", cookie, flush=True)
        wait = bytearray(48)
        struct.pack_into("<QI4xQ", wait, 0, cookie, len(registers), C.addressof(result))
        fcntl.ioctl(mdp, 0x80307815, wait)
        print("MMIO", list(map(hex, expected)), "GCE", list(map(hex, result)))
        if list(result) != expected:
            raise RuntimeError("GCE read mismatch")
