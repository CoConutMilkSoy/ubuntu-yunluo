#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Guard RTC restoration and the conversion of measured charge into UI SOC."""
from pathlib import Path
import re
import sys

text = Path(sys.argv[1]).read_text()
init = re.search(r"void fgr_dod_init\(struct mtk_battery \*gm\)\n\{(.*?)\n\}", text, re.S)
assert init, "fgr_dod_init not found"
body = init[1]
assert "algo->rtc_ui_soc = UNIT_TRANS_100 * con0_uisoc;" in body
assert "algo->ui_soc = algo->ui_d0_soc;" in body
assert "fgr_rebase_stale_uisoc" not in text, "boot must not overwrite persisted RTC UI SOC"
assert "fgr_chr_full_int_handler" in text, "charger-confirmed full handler missing"
print("L83 gauge UI: persisted RTC percentage is restored without boot-time rebasing OK")

# Replay the full-charge divergence on L83. The separate INT1 trigger is
# half a percent, and must not be counted as an entire UI step.
threshold = text.split("void fgr_update_uisoc_threshold(", 1)[1].split("\n}", 1)[0]
assert "algo->ht_gap = algo->quse_tb1 / 100;" in threshold
assert "algo->lt_gap = algo->ht_gap;" in threshold
for direction in ("h", "l"):
    fn = f"void fgr_bat_int2_{direction}_handler("
    handler = text.split(fn, 1)[1].split("\n}", 1)[0]
    assert "algo->soc" not in handler
    assert f"DIV_ROUND_CLOSEST(delta_car_bat0 * UNIT_TRANS_100, algo->{direction}t_gap)" in handler
print("L83 gauge UI: both directions use the same capacity per percentage point OK")

# On v40 the BMS exposed Android daemon values (zero until EOC) even
# though the kernel gauge already had a valid temperature-adjusted QUSE.
driver = Path(sys.argv[1]).with_name("mtk_battery.c").read_text()
for supply in ("battery", "bms"):
    getter = driver.split(f"static int {supply}_psy_get_property(", 1)[1].split("\n}", 1)[0]
    full = getter.split("case POWER_SUPPLY_PROP_CHARGE_FULL:", 1)[1].split("case ", 1)[0]
    assert full.strip() == "return l83_charge_uah(gm, 100, val);", supply
print("L83 gauge: battery and BMS use the same kernel charge estimate OK")
