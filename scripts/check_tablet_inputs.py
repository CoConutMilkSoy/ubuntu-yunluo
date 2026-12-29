#!/usr/bin/env python3
"""Read-only GNOME input checks. Use --mic to sample 2s of audio in RAM."""

import argparse
import array
import math
from pathlib import Path
import statistics
import subprocess
import time

import dbus


def get(bus, service, path, interface, key):
    obj = bus.get_object(service, path)
    return dbus.Interface(obj, dbus.PROPERTIES_IFACE).Get(interface, key)


def check_lid():
    service = "org.freedesktop.login1"
    obj = "/org/freedesktop/login1"
    manager = service + ".Manager"
    bus = dbus.SystemBus()
    lid = bool(get(bus, service, obj, manager, "LidClosed"))
    action = str(get(bus, service, obj, manager, "HandleLidSwitch"))
    backlight = Path("/sys/class/backlight/yunluo-panel/bl_power")
    if backlight.exists():
        panel = "Off" if int(backlight.read_text()) else "On"
        unit = ["systemctl", "is-active", "--quiet", "yunluo-mainline-lid"]
    else:
        panel = Path("/sys/class/drm/card0-DSI-1/dpms").read_text().strip()
        unit = ["systemctl", "--user", "is-active", "--quiet", "yunluo-lid"]
    print("Cover", "closed" if lid else "open", "policy", action, "panel", panel)
    subprocess.run(unit, check=True)
    if action != "lock":
        raise RuntimeError("Unexpected lid policy")


def check_motion():
    service = "net.hadess.SensorProxy"
    bus = dbus.SystemBus()
    if not get(bus, service, "/net/hadess/SensorProxy", service, "HasAccelerometer"):
        raise RuntimeError("SensorProxy has no accelerometer")
    interface = "org.gnome.Mutter.DisplayConfig"
    managed = get(
        dbus.SessionBus(),
        interface,
        "/org/gnome/Mutter/DisplayConfig",
        interface,
        "PanelOrientationManaged",
    )
    print("GNOME panel orientation managed", bool(managed))
    devices = Path("/sys/bus/iio/devices")
    for f in devices.glob("*/in_anglvel_x_raw"):
        print(
            "Angular velocity device", f.parent, (f.parent / "name").read_text().strip()
        )
    if not any(devices.glob("*/in_anglvel_x_raw")):
        print("No angular velocity channel reported")
    device = next(devices.glob("*/in_accel_x_raw")).parent
    scale = float((device / "in_accel_scale").read_text())
    axes = [device / f"in_accel_{axis}_raw" for axis in "xyz"]
    # Since v40 the driver exposes chip axes. Match iio-sensor-proxy's
    # panel coordinates without applying the rotation twice on old kernels.
    matrix = ((1, 0, 0), (0, 1, 0), (0, 0, 1))
    for attr in ("in_accel_mount_matrix", "in_mount_matrix", "mount_matrix"):
        path = device / attr
        if path.exists():
            matrix = tuple(tuple(map(float, row.split(","))) for row in path.read_text().split(";"))
            if len(matrix) != 3 or any(len(row) != 3 for row in matrix):
                raise RuntimeError("Invalid IIO mount matrix")
            break
    samples = []
    for _ in range(40):
        vector = [int(f.read_text()) * scale for f in axes]
        samples.append(tuple(sum(v * k for v, k in zip(vector, row)) for row in matrix))
        time.sleep(0.05)
    print(
        (device / "name").read_text().strip(),
        "mean xyz (m/s²)",
        *(round(statistics.mean(v), 4) for v in zip(*samples)),
    )
    print(
        "Standard deviation (m/s²)",
        *(round(statistics.pstdev(v), 4) for v in zip(*samples)),
    )
    norm = statistics.mean(math.hypot(*s) for s in samples)
    print("Mean magnitude (m/s²)", round(norm, 3))
    if not 7 < norm < 13 or len(set(samples)) == 1:
        raise RuntimeError("Unexpected acceleration, retry with the tablet stationary")
    print(
        "Orientation",
        str(
            get(
                bus,
                service,
                "/net/hadess/SensorProxy",
                service,
                "AccelerometerOrientation",
            )
        ),
    )


def check_mic(sample):
    status = subprocess.check_output(["wpctl", "status", "-n"], text=True)
    node = next((f"alsa_input.platform-{card}.HiFi__Mic__source"
                 for card in ("soc_sound", "sound")
                 if f"alsa_input.platform-{card}.HiFi__Mic__source" in status), None)
    if not node:
        raise RuntimeError("PipeWire internal microphone missing")
    print("PipeWire", node)
    if not sample:
        return
    print("Sampling two seconds of stereo microphone levels", flush=True)
    cmd = [
        "pw-record",
        "--target=" + node,
        "--raw",
        "--rate=48000",
        "--format=s16",
        "--channels=2",
        "-",
    ]
    # timeout also bounds a missing, muted or disconnected stream.
    with subprocess.Popen(["timeout", "8", *cmd], stdout=subprocess.PIPE) as proc:
        data = proc.stdout.read(2 * 48000 * 2 * 2)
        proc.terminate()
    if len(data) != 2 * 48000 * 2 * 2:
        raise RuntimeError("Short audio capture")
    audio = array.array("h", data)
    for i in range(2):
        channel = audio[i::2]
        rms = statistics.pstdev(channel)
        if rms == 0:
            raise RuntimeError("Constant channel, check mute and input gain")
        print(
            "Channel",
            i + 1,
            "RMS (dBFS)",
            round(20 * math.log10(rms / 32768), 1),
            "peak",
            max(map(abs, channel)),
        )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--mic",
        action="store_true",
        help="open the built-in microphones for two seconds",
    )
    args = parser.parse_args()
    check_lid()
    check_motion()
    check_mic(args.mic)
