"""Idle-only P2 coefficient round trip on the MT6789. No DMA or enable writes."""

import json
import mmap
import struct
import sys
from hashlib import sha256
from pathlib import Path

data = Path(sys.argv[1]).read_bytes()
if (
    sha256(data).hexdigest()
    != "afda5cc4b9c53642efe93acf50be18f459520f091efa4e4ece4a2bf5c7b11da7"
):
    raise ValueError("Unknown P2 fixture")
if not Path("/sys/bus/platform/drivers/camera-dip/15021000.dip_a0").exists():
    raise RuntimeError("DIP not bound")
profiles = json.loads(data)
word = struct.Struct("<I")
with open("/dev/camera-dip", "r+b", buffering=0) as device, mmap.mmap(
    device.fileno(), 0xC000, offset=0x15021000
) as regs:

    def read(i):
        return word.unpack_from(regs, i)[0]

    def idle():
        if (
            read(0x1000)
            or read(0x1004) != 2
            or any(read(i) for i in range(0x1010, 0x102C, 4))
        ):
            raise RuntimeError("DIP not idle")

    idle()
    for name in profiles[0]["modules"]:
        saved = {i: read(i) for i, _ in profiles[0]["modules"][name]}
        if not all(i % 4 == 0 and 0x2200 <= i <= 0x6194 for i in saved):
            raise ValueError(name)
        try:
            for profile in profiles:
                idle()
                values = dict(profile["modules"][name])
                if values.keys() != saved.keys():
                    raise ValueError(name)
                for i, v in values.items():
                    word.pack_into(regs, i, v)
                diff = [hex(i) for i, v in values.items() if read(i) != v]
                print(
                    profile["sensor"],
                    name,
                    len(values),
                    "mismatch",
                    len(diff),
                    diff[:4],
                    flush=True,
                )
                if diff:
                    raise RuntimeError(name)
        finally:
            for i, v in saved.items():
                word.pack_into(regs, i, v)
            if any(read(i) != v for i, v in saved.items()):
                raise RuntimeError("Restore failed: " + name)
