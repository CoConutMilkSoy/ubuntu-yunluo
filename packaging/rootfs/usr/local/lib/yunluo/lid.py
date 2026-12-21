"""Follow SW_LID through logind. Never unlock the session on lid-open."""

import dbus
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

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
        apply()


def power_changed(interface, changed, invalidated):
    # A notification or touch under the cover may otherwise relight the panel.
    if changed.get("PowerSaveMode") == 0 and login.Get(MANAGER, "LidClosed"):
        GLib.timeout_add(150, apply)


login.connect_to_signal("PropertiesChanged", lid_changed, arg0=MANAGER)
display.connect_to_signal("PropertiesChanged", power_changed, arg0=DISPLAY)
if login.Get(MANAGER, "LidClosed"):
    apply()
GLib.MainLoop().run()
