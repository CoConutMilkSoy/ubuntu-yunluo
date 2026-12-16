from panel_serial import cmd
user='runuser -u yunluo -- env XDG_RUNTIME_DIR=/run/user/1000 DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus '
for s in [
 'systemctl is-active yunluo-gnome-test yunluo-backlight yunluo-gpu bluetooth yunluo-bt NetworkManager; loginctl show-seat seat0 -p ActiveSession; nmcli -t -f DEVICE,STATE device status |command grep -E "^(wlan0|wlan1|ap0):"',
 'bluetoothctl show | command grep -E "Powered:|No default|Discovering:"; cat /sys/class/rfkill/rfkill*/type; cat /sys/class/rfkill/rfkill*/soft',
 'upower -e; upower -i /org/freedesktop/UPower/devices/DisplayDevice |command grep -E "percentage:|state:|present:|power supply:"; cat /sys/class/power_supply/battery/capacity /sys/class/power_supply/battery/status',
 'ls /sys/class/backlight; cat /sys/class/leds/lcd-backlight/brightness; ls /sys/bus/iio/devices/iio:device*/in_illuminance* /dev/hf_manager 2>/dev/null; systemctl is-active iio-sensor-proxy; command grep -E "^(hf_manager|sensorhub|scp) " /proc/modules |cut -d" " -f1',
 'command grep -m1 "mode:" /sys/kernel/debug/dri/0/state; dmesg | command grep -F "frame underflow" |tail -2; command grep ^LANG= /etc/default/locale; fc-match :lang=zh-cn',
 user+'gnome-extensions info ubuntu-dock@ubuntu.com',user+'gsettings get org.gnome.desktop.input-sources sources',user+'gsettings get org.gnome.desktop.interface show-battery-percentage',user+'gsettings get org.gnome.settings-daemon.plugins.power ambient-enabled',
 'journalctl -b _COMM=gnome-shell --no-pager -o cat |command grep -Ei "ubuntu-dock|dash-to-dock|svg|icon theme" |tail -5 |cut -c1-140']:
 cmd(s)
