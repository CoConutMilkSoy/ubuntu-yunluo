#!/usr/bin/python3
# SPDX-License-Identifier: GPL-3.0-only
"""Persist equivalent full discharges from the MT6366 CAR (0.1 mAh)."""
import json
import os
from pathlib import Path
import signal
import time

ROOT = Path("/var/lib/yunluo-charge")
STATE = ROOT / "discharge.json"
BOOT = Path("/proc/sys/kernel/random/boot_id").read_text().strip()
BAT = Path("/sys/class/power_supply/battery")
CAR = Path("/sys/class/power_supply/mtk-gauge/coulomb_get")
FULL = int((BAT / "charge_full_design").read_text()) // 100
if FULL != 80000:
    raise ValueError("Unexpected L83 design capacity")
stopping = False


def stop(*_):
    global stopping
    stopping = True


def save(total, car, now):
    tmp = STATE.with_suffix(".new")
    with tmp.open("w") as out:
        json.dump(dict(total=total, car=car, boot=BOOT, seconds=now), out)
        out.flush()
        os.fsync(out.fileno())
    tmp.replace(STATE)
    fd = os.open(ROOT, os.O_DIRECTORY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def main():
    signal.signal(signal.SIGTERM, stop)
    data = json.loads(STATE.read_text()) if STATE.exists() else {}
    total = data.get("total", 0)
    if not isinstance(total, int) or total < 0:
        raise ValueError("Invalid discharge counter")
    previous = data["car"] if data.get("boot") == BOOT else None
    then = data.get("seconds", 0)
    baseline = ROOT / "android-cycles"
    known = baseline.exists()
    offset = int(baseline.read_text()) if known else 0
    if not 0 <= offset <= 100000:
        raise ValueError("Invalid Android cycle count")
    saved = published = None
    while True:
        now = time.clock_gettime(time.CLOCK_BOOTTIME)
        car = int(CAR.read_text())
        if previous is not None:
            delta = previous - car
            # Reject counter resets and implausible jumps above 10 A.
            if 0 < delta <= (now - then) * 10000 / 360 + 2:
                total += delta
        cycles = offset + total // FULL
        if saved is None or stopping or total - saved >= 100 or cycles != published:
            save(total, car, now)
            saved = total
        if cycles != published:
            (BAT / "cycle_count").write_text(str(cycles))
            if known and published is None:
                (switch,) = Path("/sys/bus/i2c/devices").glob("*-006a/history_known")
                switch.write_text("1")
            published = cycles
        if stopping:
            return
        previous, then = car, now
        time.sleep(10)


if __name__ == "__main__":
    main()
