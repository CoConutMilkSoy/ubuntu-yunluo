#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Read-only smoke test on a Redmi Pad connected to a computer over USB."""
from pathlib import Path
import subprocess
import time


def read(node, attribute):
    return (node / attribute).read_text().strip()


def require(ok, reason):
    if not ok:
        raise RuntimeError(reason)


def check_charge(power):
    battery = power / "battery"
    # QUSE changes with temperature. Compare within one stable snapshot.
    for _ in range(5):
        full = int(read(battery, "charge_full"))
        soc = int(read(battery, "capacity"))
        bms = int(read(power / "bms", "charge_full"))
        counter = int(read(battery, "charge_counter"))
        if full == int(read(battery, "charge_full")) and soc == int(read(battery, "capacity")):
            require(full > 0 and bms == full, f"charge_full: battery={full}, bms={bms}")
            require(counter * 100 == full * soc, f"charge_counter={counter}, full={full}, soc={soc}")
            print(f"battery and BMS {full} µAh, counter {counter} µAh at {soc}%")
            return
        time.sleep(.1)
    raise RuntimeError("no stable battery snapshot")


def main():
    power = Path("/sys/class/power_supply")
    battery, usb = power / "battery", power / "usb"
    port, = Path("/sys/class/typec").glob("port[0-9]")
    switch, = Path("/sys/class/usb_role").glob("*")
    udc, = Path("/sys/class/udc").glob("musb-hdrc*")
    vbus, = (r for r in Path("/sys/class/regulator").glob("regulator.*")
             if read(r, "name") == "usb-otg-vbus")
    controller = (port / "device").resolve()
    require((controller / "driver").resolve().name == "wusb3801",
            "incorrect Type-C driver")
    require(not list(vbus.glob("*i2c-vbus")), "I2C controller claimed connector VBUS")
    require(any(p.resolve() == controller for p in vbus.glob("*-vbus")),
            "WUSB3801 is not a VBUS consumer")
    for service in ("power", "cycles", "usb"):
        subprocess.run(["systemctl", "is-active", "--quiet", "yunluo-mainline-" + service],
                       check=True)
    for _ in range(10):
        require(read(battery, "present") == "1", "no battery")
        capacity = int(read(battery, "capacity"))
        require(0 <= capacity <= 100, "invalid battery capacity")
        require(read(usb, "online") == "1" and read(usb, "present") == "1", "no USB power")
        require(read(switch, "role") == "device" and read(udc, "state") == "configured",
                "USB Ethernet disconnected")
        require("[device]" in read(port, "data_role") and "[sink]" in read(port, "power_role"),
                "unexpected Type-C roles")
        require(read(vbus, "state") == "disabled" and read(vbus, "num_users") == "0",
                "boost while connected to host")
        if "[SDP]" in read(usb, "usb_type"):
            require(int(read(usb, "input_current_limit")) <= 500000, "SDP input limit")
        time.sleep(.2)
    path = "/org/freedesktop/UPower/devices/DisplayDevice"
    for prop, expected in (("IsPresent", "true"), ("Percentage", capacity)):
        value = subprocess.check_output(["busctl", "--system", "get-property",
                                        "org.freedesktop.UPower", path,
                                        "org.freedesktop.UPower.Device", prop], text=True).split()[1]
        require(value == expected if prop == "IsPresent" else abs(float(value) - expected) <= 1,
                f"UPower {prop}: {value}, expected {expected}")
    print(f"battery {capacity}%, UPower present, USB device/sink, boost off, "
          f"{read(port, 'orientation')}, {read(usb, 'voltage_now')} uV")
    check_charge(power)


if __name__ == "__main__":
    main()
