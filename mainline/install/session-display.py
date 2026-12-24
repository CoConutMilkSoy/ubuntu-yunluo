# SPDX-License-Identifier: GPL-3.0-only
"""Follow SW_LID through logind. Never unlock the session on lid-open."""

import dbus
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import Gio, GLib

LOGIN = "org.freedesktop.login1"
MANAGER = LOGIN + ".Manager"
DISPLAY = "org.gnome.Mutter.DisplayConfig"
PROPS = "org.freedesktop.DBus.Properties"

DBusGMainLoop(set_as_default=True)
system = dbus.SystemBus()
session = dbus.SessionBus()
login = dbus.Interface(system.get_object(LOGIN, "/org/freedesktop/login1"), PROPS)
display = dbus.Interface(
    session.get_object(DISPLAY, "/org/gnome/Mutter/DisplayConfig"), PROPS
)


config = dbus.Interface(session.get_object(DISPLAY, "/org/gnome/Mutter/DisplayConfig"), DISPLAY)
touch = Gio.Settings.new("org.gnome.settings-daemon.peripherals.touchscreen")
keys = Gio.Settings.new("org.gnome.settings-daemon.plugins.media-keys")
shortcuts = keys.get_strv("screensaver")
# KEY_SCREENLOCK (152) plus the XKB offset. Preserve custom shortcuts.
if "0xa0" not in shortcuts:
    keys.set_strv("screensaver", [*shortcuts, "0xa0"])

rotation = None


def internal_layout():
    serial, monitors, logical, _ = config.GetCurrentState()
    if len(monitors) != 1 or len(logical) != 1 or monitors[0][0][0] != "DSI-1":
        return None
    mode = next((m[0] for m in monitors[0][1] if m[-1].get("is-current")), None)
    if mode:
        return serial, logical[0], mode


def remember():
    global rotation
    if login.Get(MANAGER, "LidClosed") or display.Get(DISPLAY, "PowerSaveMode") != 0:
        return
    layout = internal_layout()
    if layout:
        rotation = int(layout[1][3])


def restore():
    if rotation is None or not touch.get_boolean("orientation-lock"):
        return
    if login.Get(MANAGER, "LidClosed"):
        return
    layout = internal_layout()
    if not layout:
        return
    serial, logical, mode = layout
    x, y, scale, current, primary = logical[:5]
    if current != rotation:
        # Temporary apply keeps monitors.xml and the active mode/scale intact.
        config.ApplyMonitorsConfig(serial, 1, [
            (x, y, scale, rotation, primary, [("DSI-1", mode, {})])], {})


def monitors_changed():
    # Mutter can reset the transform before logind publishes LidClosed.
    GLib.timeout_add(1000, remember)


def apply():
    # Read current state again in case a short open/close happened during modeset.
    closed = login.Get(MANAGER, "LidClosed")
    if not display.Get(DISPLAY, "HasExternalMonitor"):
        mode = 3 if closed else 0
        if display.Get(DISPLAY, "PowerSaveMode") != mode:
            display.Set(DISPLAY, "PowerSaveMode", dbus.Int32(mode))
    return GLib.SOURCE_REMOVE


def lid_changed(interface, changed, invalidated):
    if "LidClosed" in changed or "LidClosed" in invalidated:
        try:
            restore()
        except dbus.DBusException as error:
            print("Display reconfiguration pending:", error)
        finally:
            apply()
        if not login.Get(MANAGER, "LidClosed"):
            GLib.timeout_add(300, restore)


def power_changed(interface, changed, invalidated):
    # A notification or touch under the cover may otherwise relight the panel.
    if changed.get("PowerSaveMode") == 0 and login.Get(MANAGER, "LidClosed"):
        GLib.timeout_add(150, apply)


config.connect_to_signal("MonitorsChanged", monitors_changed)
touch.connect("changed::orientation-lock", lambda *_: remember())
remember()
login.connect_to_signal("PropertiesChanged", lid_changed, arg0=MANAGER)
display.connect_to_signal("PropertiesChanged", power_changed, arg0=DISPLAY)
if login.Get(MANAGER, "LidClosed"):
    apply()
GLib.MainLoop().run()
