"""Check the common DM_D1 coefficient prefix on idle MT6789 DIP A.

The per-ISO DM record has 24 words. Only the first 13 have been correlated
with the contiguous hardware fields. Do not program the remaining fields
as a block. This check does not enable DMA or start an image job.
"""

import json
import mmap
import struct
import sys
from pathlib import Path

DM = 0x25C0
prefix = struct.Struct("<13I")
profiles = json.loads(Path(sys.argv[1]).read_text())
if [p["sensor"] for p in profiles] != ["gc08a3", "hi846"]:
    raise RuntimeError("Unexpected sensor pair")
if not Path("/sys/bus/platform/drivers/camera-dip/15021000.dip_a0").exists():
    raise RuntimeError("DIP A not bound")
with open("/dev/camera-dip", "r+b", buffering=0) as device:
    with mmap.mmap(device.fileno(), 0xC000, offset=0x15021000) as regs:

        def read(offset):
            return struct.unpack_from("<I", regs, offset)[0]

        def write(values):
            for i, value in enumerate(values):
                struct.pack_into("<I", regs, DM + 4 * i, value)

        if (
            read(0x1000)
            or read(0x1004) != 2
            or any(read(i) for i in range(0x1010, 0x102C, 4))
        ):
            raise RuntimeError("DIP not idle")
        saved = prefix.unpack_from(regs, DM)
        try:
            for profile in profiles:
                values = tuple(profile["dm"][:13])
                write(values)
                got = prefix.unpack_from(regs, DM)
                changed = [i for i, (a, b) in enumerate(zip(values, got)) if a != b]
                print(profile["sensor"], "mismatched indices:", changed)
                if changed:
                    raise RuntimeError("DM readback failed")
        finally:
            write(saved)
            if prefix.unpack_from(regs, DM) != saved:
                raise RuntimeError("DM restore failed")
