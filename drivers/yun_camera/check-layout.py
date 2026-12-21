"""Offline ISP6s CQ geometry check, using the board's own libdip_drv."""

from hashlib import sha256
from pathlib import Path
from struct import unpack_from
import sys

blob = Path(sys.argv[1]).read_bytes()
if (
    sha256(blob).hexdigest()
    != "d9e2fca62352711db6eb463b3e38dc2a3e5e886b5a6aed79eb6da8440c400227"
):
    raise ValueError("Unknown libdip_drv revision")
# VirDipDrvImp::getCQModuleInfo: 12-byte entries; offset and length in words
# are at +4 and +8. The register offset itself is in bytes.
for index in range(150):
    offset, words = unpack_from("<II", blob, 0x57B8 + 12 * index + 4)
    if offset % 4 or not 1 <= words <= 1024 or offset + words * 4 > 0xC000:
        raise ValueError((index, offset, words))
    address = 0x21000 + offset
    flags = ((address >> 16) << 29) | ((words - 1) << 16) | (address & 65535)
    if index in (0, 3, 46, 65, 148, 149):
        print(index, hex(offset), words, hex(flags))
    if index == 65 and (offset, words) != (0x25C0, 26):
        raise ValueError("Unexpected DM_D1 layout")
