#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Verify OVL reads an actual Panfrost DMA-BUF and count hardware vblanks.

Run as root on the tablet during an active GNOME session. No pixel readback.
"""
import ctypes as c
import os
from pathlib import Path
import re
import time


class Request(c.Structure):
    _fields_ = [("type", c.c_uint), ("sequence", c.c_uint), ("signal", c.c_ulong)]


class Reply(c.Structure):
    _fields_ = [("type", c.c_uint), ("sequence", c.c_uint),
                ("seconds", c.c_long), ("useconds", c.c_long)]


class Vblank(c.Union):
    _fields_ = [("request", Request), ("reply", Reply)]


def read_state(path):
    return {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)", path.read_text())}


def attached(inode):
    lines = Path("/sys/kernel/debug/dma_buf/bufinfo").read_text().splitlines()
    found = False
    for line in lines:
        fields = line.split()
        if len(fields) >= 6 and fields[0].isdigit() and fields[5].isdigit():
            found = int(fields[5]) == inode
        elif found and line.strip() == "13000000.gpu":
            return True
    return False


def check():
    base = Path("/sys/kernel/debug/dri")
    node = next(p for p in base.glob("[0-9]*/yunluo_scanout") if p.parent.name.isdigit())
    for _ in range(20):
        state = read_state(node)
        if state.get("addr_match") and state.get("inode") and attached(state["inode"]):
            break
        time.sleep(0.05)
    else:
        raise RuntimeError(f"No shared Panfrost/OVL scanout found: {state}")
    assert state["pitch"] == state["hw_pitch"]
    print("Shared Panfrost + OVL", state, flush=True)
    lib = c.CDLL("libdrm.so.2", use_errno=True)
    lib.drmWaitVBlank.argtypes = [c.c_int, c.POINTER(Vblank)]
    with open("/dev/dri/card" + node.parent.name, "rb+", buffering=0) as dev:
        def wait(n):
            v = Vblank()
            v.request = Request(1, n, 0)
            if lib.drmWaitVBlank(dev.fileno(), c.byref(v)):
                raise OSError(c.get_errno(), os.strerror(c.get_errno()))
            return v.reply.sequence, v.reply.seconds + v.reply.useconds / 1e6

        first, start = wait(1)
        last, end = wait(45)
    after = read_state(node)
    rate = ((last - first) % 2**32) / (end - start)
    print("Hardware interrupts", after["vblanks"] - state["vblanks"],
          "refresh", round(rate, 2), "Hz")
    assert after["vblanks"] - state["vblanks"] >= 44
    assert abs(rate - (90 if state["vfp"] in (26, 294) else 60)) < 3


if __name__ == "__main__":
    check()
