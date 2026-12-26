#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Import the L83 sensor preview sequences and ISP6s DIP reset defaults."""
import hashlib
from pathlib import Path
import re

vendor = Path(__file__).resolve().parents[2] / "kernel/vic/drivers/misc/mediatek"
sensors = vendor / "imgsensor/src/common/v1_1"


def source(path, digest):
    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != digest:
        raise SystemExit(f"Unexpected camera source {path}")
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", data.decode(), flags=re.S)


def emit(name, text, tables, bits):
    print(f"static const struct cam_reg {name}[] = {{")
    for table in tables:
        body = text.split(table + "[", 1)[1].split("=", 1)[1].split("};", 1)[0]
        fields = [s.strip() for s in re.sub("[{}]", "", body).split(",") if s.strip()]
        assert fields and len(fields) % 2 == 0
        for off, val in zip(fields[::2], fields[1::2]):
            off, val = int(off, 0), int(val.replace("GC08A3_MIRROR", "0"), 0)
            assert 0 <= off < 65536 and 0 <= val < (1 << bits)
            if bits == 32:
                assert off % 4 == 0 and off < 0xc000
            print(f"\t{{ {off:#06x}, {val:#x} }},")
    print("};")


print("// SPDX-License-Identifier: GPL-2.0-only")
print("#ifdef REDMI_SENSOR_TABLES")
emit("gc08a3", source(sensors / "gc08a3_mipi_raw/gc08a3mipi_Sensor.c",
     "e4a49e0acabefa72547b600acec203a2e68ebc71adefc980ec637cc18164623b"),
     ["gc08a3_init_addr_data", "gc08a3_1632x1224_addr_data"], 8)
emit("hi846", source(sensors / "hi846_mipi_raw/hi846mipiraw_Sensor.c",
     "c88f5a2a7e0ab61f30f5346480787d46ce628f8617cf21832896c92cce9d5198"),
     ["hi846_init_setting", "hi846_preview_setting"], 16)
print("#else")
emit("dip_init", source(vendor / "cameraisp/dip/isp_6s/camera_dip.c",
     "ddbf639f184efb9ec435e877e62093affab70a5ee236900c8036abe17248f00d"),
     ["DIP_INIT_ARY"], 32)
print("#endif")
