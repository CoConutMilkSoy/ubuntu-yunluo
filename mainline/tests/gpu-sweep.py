#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Short board-only check of the installed 38-step table. Never set voltages."""
import re
from pathlib import Path
import time

base = Path("/sys/class/devfreq/13000000.gpu")
clock = Path("/sys/kernel/debug/clk/mfg_sel/clk_rate")
supplies = {p.read_text().strip().lower(): p.parent / "microvolts"
            for p in Path("/sys/class/regulator").glob("regulator.*/name")}
zones = [f.parent / "temp" for f in Path("/sys/class/thermal").glob("thermal_zone*/type")
         if f.read_text().strip() != "battery"]
battery = Path("/sys/class/power_supply/battery/temp")
rates = list(map(int, (base / "available_frequencies").read_text().split()))
minimum, maximum = base / "min_freq", base / "max_freq"
power = base / "device/power/control"
old_min, old_max, old_power = (p.read_text().strip() for p in (minimum, maximum, power))
assert len(rates) == 38 and rates == sorted(rates)
assert (int(old_min), int(old_max)) == (rates[0], rates[-1]) == (390000000, 1003000000)
assert len(zones) == 13 and (base / "governor").read_text().strip() == "simple_ondemand"
assert {"vgpu", "vsram_gpu"} <= supplies.keys() and clock.exists()
top = next(Path("/sys/kernel/debug/regmap").glob("*@0x0000000010000000"))


def pll_selected():
    table = (top / "registers").read_text()
    word = int(re.search(r"^050:\s+([0-9a-fA-F]{8})$", table, re.M)[1], 16)
    return bool(word & (1 << 18))


def check_temp():
    temps = [int(z.read_text()) for z in zones]
    if min(temps) <= 0 or max(temps) >= 60000 or not 0 < int(battery.read_text()) < 380:
        raise RuntimeError("Temperature guard")
    return max(temps)


check_temp()
assert pll_selected(), "MFG mux is still parked on the reference clock"
try:
    power.write_text("on")
    for rate in rates:
        temperature = check_temp()
        maximum.write_text(str(rate))
        minimum.write_text(str(rate))
        time.sleep(0.07)
        actual = int(clock.read_text())
        if not pll_selected():
            raise RuntimeError("MFG mux did not select MFGPLL")
        gpu = int(supplies["vgpu"].read_text())
        sram = int(supplies["vsram_gpu"].read_text())
        print(rate, actual, gpu, sram, temperature, flush=True)
        if abs(rate - actual) > 10000 or sram != 750000 or not 575000 <= gpu <= 725000:
            raise RuntimeError("Unexpected clock or voltage")
finally:
    minimum.write_text(old_min)
    maximum.write_text(old_max)
    power.write_text(old_power)
