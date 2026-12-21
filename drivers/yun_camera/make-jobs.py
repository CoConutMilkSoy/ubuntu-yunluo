"""Generate relocatable preview jobs from pinned MT6789 libraries."""

import runpy, sys, struct, hashlib, json
from pathlib import Path

d = Path(__file__).resolve().parent
p = d.parents[1] / "packaging/camera"
if not __debug__:
    raise ValueError("assertions required")
v = Path(sys.argv[1])
sys.argv[1] = str(v / "libdpframework.so")
gen = runpy.run_path(str(d / "check-tpipe.py"))["generate"]
drv = (v / "libdip_drv.so").read_bytes()
assert (
    hashlib.sha256(drv).hexdigest()
    == "d9e2fca62352711db6eb463b3e38dc2a3e5e886b5a6aed79eb6da8440c400227"
)
mods = [
    1,
    2,
    3,
    34,
    35,
    46,
    47,
    48,
    49,
    56,
    58,
    60,
    65,
    71,
    73,
    77,
    82,
    83,
    84,
    88,
    103,
    106,
    109,
    112,
    113,
    138,
]
for slot, phase in enumerate((2, 3)):
    reg = bytearray(0xC000)
    tdr = gen(8, phase)
    cq = bytearray(
        struct.pack("<II", 0x04004184, 0) * 150 + struct.pack("<II", 0x1C000000, 0)
    )
    for i in mods:
        off, n = struct.unpack_from("<II", drv, 0x57BC + i * 12)
        assert off % 4 == 0 and off + n * 4 <= len(reg)
        a = 0x21000 + off
        cmd = ((a >> 16) << 29) | ((n - 1) << 16) | (a & 65535)
        struct.pack_into("<II", cq, i * 8, cmd, off)

    def put(o, *values):
        struct.pack_into("<%dI" % len(values), reg, o, *values)

    for group, vs in json.load(open(p / "p2.json"))[slot]["modules"].items():
        for off, val in vs:
            put(off, val)
    put(0x41C0, 1, 15)
    put(0x61C0, 1, 15)
    put(0x4200, 0x1FF0050, 0xFF0000)
    put(0x5000, 0x1FF0051, 0xFF0000)
    # Keep both stages clocked. ISP_MGR_IGGM::apply_P2 and ISP_MGR_GGM::apply_P2
    # encode bypass as bit 0. The first GGM applies the sensor curve.
    put(0x2300, 4096, 4096, 4096, 4096, 0)
    put(0x58C0, 0x1FFF)
    put(0x5D80, 0xF07FF)
    put(0x1C, 0xD0C00FF)
    put(0x204, 0, 0, 1631, 1223, 1632)
    put(0x894, 0, 0, 3263, 1223, 3264)
    put(0x1010, 0x12A1, 6, 0x1000C9DB, 0x100000C, 0, 1, 8)
    put(0x1040, 0, 0x14500)
    # Keep the two precision fields from the normal P2 path (0x3cac0).
    put(0x1050, 8, 9, phase | 0x30000010)
    put(0x1060, 1, 84, 0x12A1, 6, 0x1000C9DB, 0x100000C, 1, 8)
    put(0x7980, 0)
    payload = cq + reg + tdr
    (p / f"job{slot}.bin").write_bytes(payload)
    print(slot, len(payload), hashlib.sha256(payload).hexdigest())
