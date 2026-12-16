from pathlib import Path
import os,tty,time,select
os.chdir(Path(__file__).resolve().parents[1]);p=Path('/sys/class/tty/ttyACM0').resolve();assert any((d/'product').is_file() and (d/'product').read_text().strip()=='yunluo-console' for d in p.parents)
f=os.open('/dev/ttyACM0',os.O_RDWR|os.O_NOCTTY|os.O_NONBLOCK);tty.setraw(f)
cmds=['','/yun/battery; cat /proc/uptime','cd /sys/class/thermal; for z in thermal_zone*; do test -d "$z" || break; echo $z $(cat $z/type $z/temp $z/mode $z/policy); done','for c in cooling_device*; do test -d "$c" || break; echo $c $(cat $c/type $c/cur_state $c/max_state); done','for z in thermal_zone*; do for t in $z/trip_point_*_temp; do test -f "$t" && echo $t $(cat $t ${t%temp}type); done; done','for p in /sys/devices/system/cpu/cpufreq/policy*; do echo $p; cat $p/scaling_driver $p/scaling_governor $p/scaling_min_freq $p/scaling_cur_freq $p/scaling_max_freq; done','dmesg |grep -iE "thermal|lvts|cpufreq" |tail -12']
with open('logs/thermal-native.txt','a') as log:
 for cmd in cmds:
  os.write(f,(cmd+'\r').encode());buf=b'';end=time.monotonic()+4
  while time.monotonic()<end:
   if not select.select([f],[],[],.6)[0] and buf:break
   try:b=os.read(f,4096)
   except BlockingIOError:time.sleep(.05);continue
   if not b:break
   buf+=b
  s=buf.decode(errors='replace');print(s);print(s,file=log)
os.close(f)
