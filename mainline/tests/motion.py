#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""On-device IIO, SensorProxy and fixed tablet posture checks. Run as root."""
import fcntl
import math
import os
from pathlib import Path
import statistics
import struct
import time

import dbus


def require(value, reason):
    if not value:
        raise RuntimeError(reason)


def text(path):
    return path.read_text().strip()


def tablet():
    switch, = (f.parent for f in Path("/sys/class/input").glob("event*/device/name")
               if text(f) == "yunluo-tablet-mode")
    require("spi" not in str(switch.resolve()), "posture depends on accelerometer")
    with Path("/dev/input", switch.parent.name).open("rb", buffering=0) as f:
        # EVIOCGSW(4), bit 1 = SW_TABLET_MODE.
        bits, = struct.unpack("I", fcntl.ioctl(f.fileno(), 0x8004451b, bytes(4)))
        require(bits & 2, "not in tablet mode")


def check_tail(dev, scale):
    # SensorProxy reads every 700 ms. Only drain leftover scans after its
    # final release, while the trigger is off and the device is suspended.
    if int(text(dev / "buffer/data_available")) < 3:
        print("Too few residual scans for timing check")
        return
    fd = os.open(Path("/dev", dev.name), os.O_NONBLOCK | os.O_RDONLY)
    try:
        require(text(dev / "buffer/enable") == "0", "sensor reclaimed during timing check")
        data = os.read(fd, 4096)
    finally:
        os.close(fd)
    frames = list(struct.iter_unpack("<hhh2xq", data))
    require(len(frames) >= 3, "short IIO read")
    require(all(7 < math.hypot(*f[:3]) * scale < 13 for f in frames), "invalid IIO scans")
    periods = [(b[3] - a[3]) / 1e6 for a, b in zip(frames, frames[1:])]
    period = statistics.median(periods)
    require(frames[0][3] > 0 and min(periods) > 0 and 85 < period < 115,
            f"bad timestamps, intervals (ms): {periods}")
    print(f"{len(frames)} residual scans, median interval {period:.3f} ms")


def main():
    tablet()
    dev, = (p.parent for p in Path("/sys/bus/iio/devices").glob("iio:device*/name")
            if text(p) == "bma4xy")
    parent = dev.resolve().parent
    require((parent / "driver").resolve().name == "bma4xy-spi", "wrong SPI transport")
    matrix, = dev.glob("*mount_matrix")
    require(text(matrix).replace(" ", "") == "0,1,0;1,0,0;0,0,1", "mount matrix")
    require(text(dev / "scan_elements/in_timestamp_type") == "le:s64/64>>0", "timestamp")
    for axis in "xyz":
        require(text(dev / f"scan_elements/in_accel_{axis}_type") == "le:s16/16>>0", "axis format")

    name = "net.hadess.SensorProxy"
    sensor = dbus.SystemBus().get_object(name, "/net/hadess/SensorProxy")
    ctrl = dbus.Interface(sensor, name)
    props = dbus.Interface(sensor, dbus.PROPERTIES_IFACE)
    require(props.Get(name, "HasAccelerometer"), "SensorProxy has no accelerometer")
    enabled = dev / "buffer/enable"
    active = text(enabled) == "1"
    ctrl.ClaimAccelerometer()
    try:
        time.sleep(.85)
        require(text(enabled) == "1", "SensorProxy did not select the buffer")
        require(text(dev / "trigger/current_trigger") == "bma4xy-dev" + dev.name.split("device")[1],
                "no associated trigger")
        scale = float(text(dev / "in_accel_scale"))
        for index, channel in enumerate(("accel_x", "accel_y", "accel_z", "timestamp")):
            require(text(dev / f"scan_elements/in_{channel}_index") == str(index) and
                    text(dev / f"scan_elements/in_{channel}_en") == "1", f"scan: {channel}")
        # Observe the FIFO without taking frames away from SensorProxy.
        depths = []
        samples = []
        for _ in range(32):
            depths.append(int(text(dev / "buffer/data_available")))
            raw = [int(text(dev / f"in_accel_{axis}_raw")) for axis in "xyz"]
            samples.append((raw[1] * scale, raw[0] * scale, raw[2] * scale))
            time.sleep(.05)
        orientation = str(props.Get(name, "AccelerometerOrientation"))
        changes = [b - a for a, b in zip(depths, depths[1:])]
        require(min(changes) < 0 < max(changes), f"no FIFO production or consumption: {depths}")
        print("FIFO depth", min(depths), "to", max(depths), "scans, producer and reader active")
        vector = [statistics.mean(v) for v in zip(*samples)]
        require(7 < math.hypot(*vector) < 13 and len(set(samples)) > 2, "invalid acceleration")
        if abs(vector[0]) > 8:
            require(orientation == ("left-up" if vector[0] > 0 else "right-up"), "landscape")
        elif abs(vector[1]) > 8:
            require(orientation == ("bottom-up" if vector[1] > 0 else "normal"), "portrait")
        else:
            print("No dominant panel axis, orientation not checked")
        print("panel m/s²", *(round(v, 3) for v in vector), orientation, "buffer active")
        tablet()
    finally:
        ctrl.ReleaseAccelerometer()
    if not active:
        time.sleep(1.6)
        require(text(enabled) == "0", "buffer still enabled")
        require(text(parent / "power/runtime_status") == "suspended", "accelerometer still powered")
        check_tail(dev, scale)
        print("buffer released, runtime suspend OK")
    else:
        require(text(enabled) == "1", "existing sensor user lost the buffer")
        print("existing sensor user retained")


if __name__ == "__main__":
    main()
