#!/usr/bin/python3
# SPDX-License-Identifier: GPL-3.0-only
"""Mirror logind's SW_LID state to the LK-owned panel's backlight."""
from pathlib import Path
import dbus
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

DBusGMainLoop(set_as_default=True)
manager = "org.freedesktop.login1.Manager"
login = dbus.Interface(dbus.SystemBus().get_object(
    "org.freedesktop.login1", "/org/freedesktop/login1"),
    "org.freedesktop.DBus.Properties")
power = Path("/sys/class/backlight/yunluo-panel/bl_power")


def apply():
    # Re-read after a modeset, without ever unlocking the session.
    target = 4 if login.Get(manager, "LidClosed") else 0
    if int(power.read_text()) != target:
        power.write_text(f"{target}\n")
    return GLib.SOURCE_REMOVE


def changed(interface, properties, invalidated):
    if "LidClosed" in properties or "LidClosed" in invalidated:
        apply()
        GLib.timeout_add(300, apply)


login.connect_to_signal("PropertiesChanged", changed, arg0=manager)
apply()
GLib.MainLoop().run()
