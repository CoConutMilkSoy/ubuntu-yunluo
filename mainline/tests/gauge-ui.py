#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Guard the 5.10 RTC UI SOC restore path against boot-time rebasing."""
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
