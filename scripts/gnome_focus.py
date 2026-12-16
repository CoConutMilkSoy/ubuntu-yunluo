"""Read-only GNOME checks over the existing serial console."""
from panel_serial import cmd
u='runuser -u yunluo -- env XDG_RUNTIME_DIR=/run/user/1000 DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus WAYLAND_DISPLAY=wayland-0 '
queries=[
 'systemctl is-active yunluo-gnome-test yunluo-gpu yunluo-bt bluetooth serial-getty@ttyGS0; systemctl get-default; loginctl show-seat seat0 -p ActiveSession -p CanGraphical; systemctl is-enabled getty@tty1 yunluo-console',
 'cat /sys/class/backlight/yunluo-panel/actual_brightness; cat /sys/class/leds/lcd-backlight/brightness; ls -l /dev/rfkill; command -v gdm3',
 u+'timeout 3 busctl --user get-property org.gnome.SettingsDaemon.Power /org/gnome/SettingsDaemon/Power org.gnome.SettingsDaemon.Power.Screen Brightness',
 u+'timeout 3 busctl --user get-property org.gnome.SettingsDaemon.Rfkill /org/gnome/SettingsDaemon/Rfkill org.gnome.SettingsDaemon.Rfkill BluetoothHasAirplaneMode BluetoothAirplaneMode BluetoothHardwareAirplaneMode',
 u+'timeout 3 busctl --system get-property org.bluez /org/bluez/hci0 org.bluez.Adapter1 Powered',
 u+'timeout 3 ibus engine',u+'timeout 3 ibus list-engine |command grep -i libpinyin |head -2',u+'gsettings get org.gnome.desktop.input-sources sources',
 'journalctl -b _COMM=gsd-power -o cat -n 5 --no-pager |cut -c1-140; journalctl -b _COMM=gsd-rfkill -o cat -n 5 --no-pager |cut -c1-140',
 'timeout 5 env LC_ALL=C apt-get -s --no-remove --no-install-recommends install gdm3 |command grep -E "upgraded,|^E:|^Inst gdm3"']
for q in queries:cmd(q+'; echo status=$?')
