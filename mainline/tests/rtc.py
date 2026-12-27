#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Read-only checks for MT6366 RTC handoff on an installed Redmi Pad."""
from datetime import datetime, timezone
from pathlib import Path
import os
import subprocess
import time


def check(cond, message):
    if not cond:
        raise RuntimeError(message)


rtc = Path("/sys/class/rtc/rtc0")
check("mt6358-rtc" in rtc.resolve().parts, "rtc0 is not the PMIC")
check((rtc / "hctosys").read_text().strip() == "1", "kernel did not import RTC time")
rtc_time = int((rtc / "since_epoch").read_text())
drift = time.time() - rtc_time
check(abs(drift) < 120, f"system and RTC differ by {drift:.1f} seconds")
builtins = Path("/lib/modules", os.uname().release, "modules.builtin").read_text().splitlines()
for name in ("mtk-pmic-wrap", "mt6397", "rtc-mt6397"):
    check(any(p.endswith("/" + name + ".ko") for p in builtins), name + " must be built in")
print("rtc0", datetime.fromtimestamp(rtc_time, timezone.utc).isoformat(),
      f"system minus RTC {drift:.1f} s, hctosys OK")
if os.geteuid() == 0:
    log = subprocess.check_output(["journalctl", "-b", "-k", "-o", "cat", "--no-pager"], text=True)
    clock = log.find("mt6397-rtc mt6358-rtc: setting system clock to")
    init = log.find("Run /yunluo/init as init process")
    check(0 <= clock < init, "RTC did not initialise before userspace")
    print("RTC set the system clock before /yunluo/init")
