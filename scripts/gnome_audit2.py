from panel_serial import cmd
user='runuser -u yunluo -- env XDG_RUNTIME_DIR=/run/user/1000 DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus '
for query in [
 'systemctl is-active yunluo-gnome-test yunluo-console yunluo-radio yunluo-bt bluetooth yunluo-gpu serial-getty@ttyGS0; systemctl is-enabled getty@tty1 yunluo-console; systemctl get-default; loginctl show-seat seat0 -p ActiveSession -p CanGraphical; cat /sys/class/net/wlan0/operstate',
 'ls /sys/class/backlight; cat /sys/class/backlight/yunluo-panel/{brightness,actual_brightness,max_brightness}; cat /sys/class/leds/lcd-backlight/brightness; ls -l /dev/rfkill; ls /sys/class/bluetooth; bluetoothctl show |command grep -E "Powered:|No default|Discovering:|Pairable:"',
 'dpkg-query -W gdm3 gnome-settings-daemon gnome-bluetooth-3-common ibus ibus-libpinyin; systemctl show yunluo-gnome-test -p User -p PAMName -p TTYPath -p ExecStart |cut -c1-160',
 user+'systemctl --user is-active org.gnome.SettingsDaemon.Power.service org.gnome.SettingsDaemon.Rfkill.service org.freedesktop.IBus.session.GNOME.service',
 user+'gdbus call --session --dest org.gnome.SettingsDaemon.Power --object-path /org/gnome/SettingsDaemon/Power --method org.freedesktop.DBus.Properties.Get org.gnome.SettingsDaemon.Power.Screen Brightness',
 user+'gdbus call --session --dest org.gnome.SettingsDaemon.Rfkill --object-path /org/gnome/SettingsDaemon/Rfkill --method org.freedesktop.DBus.Properties.GetAll org.gnome.SettingsDaemon.Rfkill',
 user+'gsettings get org.gnome.desktop.input-sources sources; '+user+'ibus engine; '+user+'ibus list-engine |command grep -i libpinyin |head -2',
 'journalctl -b _COMM=gsd-power --no-pager -o cat -n 6 |cut -c1-140; journalctl -b _COMM=gsd-rfkill --no-pager -o cat -n 6 |cut -c1-140',
 'LC_ALL=C apt-get -s --no-remove --no-install-recommends install gdm3 |command grep -E "upgraded,|^E:|^Inst gdm3"']:
 cmd(query)
