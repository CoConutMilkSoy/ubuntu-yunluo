#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Check wrapped MTK log entries and make sure only known markers escape."""
import io
import struct
import sys
from contextlib import redirect_stdout
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from read_log import HEADER, LOG_SIZE, inspect, records

data = bytearray(LOG_SIZE)
struct.pack_into("<4I", data, HEADER, 0x785690ef, 0x500, 0, 1)
record = (b"Linux version 7.4.0-yunluo-mainline\0androidboot.serialno=private-example\0"
          b"YUNLUO_MAINLINE init kernel=7.4.0-yunluo-mainline cpus=0-7 clock=arch_sys_counter\0"
          b"YUNLUO_MAINLINE RAM test complete\0")
data[HEADER-32:HEADER] = record[:32]
data[:len(record)-32] = record[32:]
struct.pack_into("<3I", data, HEADER + 52 + 15 * 12, 3, HEADER-32, len(record)-32)
output = io.StringIO()
with redirect_stdout(output):
    if not inspect(data):
        sys.exit("wrapped record was not recognized")
if "private-example" in output.getvalue() or "cpus=0-7" not in output.getvalue():
    sys.exit("invalid log allowlist")
bad = b"Linux version 7.4.0-yunluo-mainline\0Kernel panic - not syncing"
data[0x300:0x300 + len(bad)] = bad
struct.pack_into("<3I", data, HEADER + 52, 3, 0x300, 0x300 + len(bad))
with redirect_stdout(io.StringIO()):
    if inspect(data):
        sys.exit("an older boot concealed the last failure")
ubuntu = b"\0".join(b"YUNLUO_MAINLINE ubuntu " + event for event in (
    b"start=board", b"build=0123456789abcdef", b"disk=userdata sectors=226951104 ro=1",
    b"lower=ext4 ro=1 noload=1 upper=tmpfs root=overlay",
    b"pid1=systemd root=overlay", b"private-example=never-print-this",
    b"multi=1 graphical=1 gdm=1 drm=1 greeter=1 shell=1 wayland=1",
    b"greeter=stable", b"return=complete"))
data[0x300:0x300 + len(ubuntu)] = ubuntu
struct.pack_into("<3I", data, HEADER + 52, 3, 0x300, 0x300 + len(ubuntu))
output = io.StringIO()
with redirect_stdout(output):
    if not inspect(data, ubuntu=True) or inspect(data):
        sys.exit("failed to distinguish Ubuntu from RAM diagnostics")
    if not inspect(data, True, "0123456789abcdef") or inspect(data, True, "1123456789abcdef"):
        sys.exit("stale or mismatched Ubuntu image accepted")
if "private-example" in output.getvalue() or "wayland=1" not in output.getvalue():
    sys.exit("invalid Ubuntu log allowlist")
data[0x300:0x300 + len(ubuntu)] = ubuntu.replace(b"wayland=1", b"wayland=0")
with redirect_stdout(io.StringIO()):
    if inspect(data, ubuntu=True):
        sys.exit("accepted a missing Wayland display")
for bad_data in (data[:-1], bytes(LOG_SIZE)):
    try:
        list(records(bad_data))
    except ValueError:
        continue
    sys.exit("invalid log store accepted")
print("MT6789 log store: wraparound, redaction and failed boot detection OK")
