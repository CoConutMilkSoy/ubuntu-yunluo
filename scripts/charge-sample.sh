#!/yun/sh
export PATH=/yun
cd /sys/class/power_supply || exit 1
get() { if IFS= read -r x < "$1"; then printf '%s' "$x"; else printf NA; fi; }
echo 'uptime,online,present,usb_uV,status,chip_status,capacity,bat_uV,bat_uA,avg_uA,temp_dC,health,limit_uA,notify,timer,car'
i=0
while [ "$i" -lt 1200 ]; do
 read -r stamp rest </proc/uptime
 printf %s "$stamp"
 for f in usb/online usb/present usb/voltage_now battery/status xm_charger/status battery/capacity battery/voltage_now battery/current_now battery/current_avg battery/temp battery/health xm_charger/input_current_limit mtk-master-charger/device/BatteryNotify /proc/mtk_battery_cmd/en_safety_timer mtk-gauge/coulomb_get; do
  printf ,; get "$f"
 done
 printf '\n'
 i=$((i+1));sleep 1
done
