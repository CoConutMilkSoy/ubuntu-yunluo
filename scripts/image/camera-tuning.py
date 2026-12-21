"""Extract only preview coefficients from the two pinned MT6789 tuning files.

Pass the stock vendor/lib64/mt6789 directory. Never load or execute vendor code.
"""

import hashlib
import json
from pathlib import Path
from struct import unpack_from
import sys

# File offsets of AE_0000, AWB_0000, CCM_0000, GMA_0000, OBC_0000 and
# the 50 Hz exposure program with frame exposures up to 30 ms.
SENSORS = [
    (
        "gc08a3",
        "8c67b63b3b322221d306e6507da3fff9b5ad31addf715e2011f00f7ae54d738e",
        0x6043C,
        0x79E78,
        0x7F05C,
        0xAEC48,
        0xA46A4,
        0x2492B4,
        0xAA014,
    ),
    (
        "hi846",
        "3849f85fa691be2cd728069797fe01fd52c03446fd4698959e1a9ecc21a5c5d5",
        0x44D3C,
        0x5E778,
        0x6395C,
        0x89468,
        0x81D84,
        0x21A78C,
        0x85924,
    ),
]


def extract(folder, sensor, digest, ae, awb, ccm, gma, obc, pline, dm):
    data = (folder / f"{sensor}_mipi_raw_tuning.so").read_bytes()
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError(f"Unsupported tuning revision: {sensor}")

    def words(offset, count):
        return unpack_from(f"<{count}I", data, offset)

    def signed13(x):
        return (x + 4096) % 8192 - 4096

    gains = words(awb + 83 * 4, 18)
    matrices = []
    for i in range(words(ccm, 1)[0]):
        raw = words(ccm + 16 + 24 * i, 6)
        matrix = []
        for x, y in zip(raw[::2], raw[1::2]):
            row = [signed13(x), signed13(x >> 16), signed13(y)]
            assert sum(row) == 512
            matrix.extend(row)
        matrices.append(matrix)
    curve = [v & 1023 for v in words(gma, 192)]
    assert curve == sorted(curve)
    exposure = []
    for i in range(200):
        us, gain, digital, _ = words(pline + i * 16, 4)
        if not us:
            break
        assert us <= 31000 and 1024 <= gain <= 16384 and digital >= 1024
        exposure.append((us, gain, digital))
    levels = words(obc + 15 * 4, 4)
    assert len(set(levels)) == 1
    target = words(ae + 1184 * 4, 2)
    assert target[0] == 16 * target[1]
    focus = []
    if sensor == "gc08a3":
        # gc08a3mipiraw_AF_0000, still and continuous preview tables.
        base, n, count, _, _ = words(0x73314 + 256, 5)
        assert n == count == 17 and words(0x73314 + 256, 22) == words(0x73314 + 440, 22)
        focus = [base + step for step in words(0x73314 + 276, n)]
        assert focus == sorted(set(focus)) and 0 < min(focus) < max(focus) < 1024
    return dict(
        focus=focus,
        sensor=sensor,
        dm=words(dm, 24),
        black=((1 << 22) - levels[0]) // 16,
        target=target[1],
        awb=[gains[i : i + 3] for i in range(0, 18, 3)],
        ccm=matrices,
        gamma=curve,
        exposure=exposure,
    )


if __name__ == "__main__":
    tables = [extract(Path(sys.argv[1]), *s) for s in SENSORS]
    print(json.dumps(tables, separators=(",", ":")))
