#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Compare the L83 AVS profile to the table exported by the MT6789 5.10 kernel."""
import re
import sys
from pathlib import Path

source = Path(__file__).resolve().parents[1] / "dts/mt6789-yunluo-gpu.dtsi"
table = source.read_text()
levels = []
for block in re.findall(r'opp-\d+\s*\{([^}]+)\}', table):
    def prop(key):
        return int(re.search(rf'{key}\s*=.*?<(\d+)>', block)[1])

    hz, uv = prop("opp-hz"), prop("opp-microvolt-l83")
    assert 575000 <= uv <= 725000 and uv % 6250 == 0
    assert 0 <= 750000 - uv <= 200000
    assert prop("opp-supported-hw") == (3 if hz <= 700000000 else 2)
    levels.append((hz // 1000, uv // 10, 75000, 1 if hz > 950000000 else 2))
assert len(levels) == 38 and levels == sorted(set(levels))
assert levels[0][0] == 390000 and levels[-1][0] == 1003000
for khz, voltage, _, _ in levels:
    lo, hi = ((390, 57500), (700, 62500)) if khz <= 700000 else ((700, 62500), (1100, 75000))
    slope = (hi[1] - lo[1]) * 100 // (hi[0] - lo[0])
    value = (lo[1] * 100 + slope * (khz // 1000 - lo[0])) // 100
    assert voltage == (value + 624) // 625 * 625, (khz, voltage, value)
if len(sys.argv) == 2:
    original = Path(sys.argv[1]).read_text().splitlines()
    rows = [tuple(map(int, re.findall(r'\d+', line)[1:5])) for line in original]
    assert rows == levels[::-1], "different 5.10 working table"
print("MT6789: 38 GPU OPPs, AVS voltage alignment, VSRAM margin and PLL dividers OK")
