import os,tty,select,time,pathlib
p=pathlib.Path('/sys/class/tty/ttyACM0').resolve();assert any((d/'product').is_file() and (d/'product').read_text().strip()=='yunluo-console' for d in p.parents)
f=os.open('/dev/ttyACM0',os.O_RDWR|os.O_NOCTTY|os.O_NONBLOCK);tty.setraw(f)
with open('logs/native-usb-test.txt','a') as log:
 for cmd in ['', 'tty; cat /proc/uptime; cat /proc/1/cmdline | tr "\\000" " "','cd /sys/class/power_supply; for i in battery/capacity battery/voltage_now battery/temp battery/status usb/online battery/current_now; do echo "$i"; cat "$i"; done','sh -x /yun/battery; echo rc=$?', 'cat battery/uevent | grep -E "CAPACITY|STATUS|VOLTAGE_NOW|TEMP="; cat usb/uevent | grep ONLINE']:
  os.write(f,(cmd+'\r').encode());buf=b'';end=time.monotonic()+3
  while time.monotonic()<end and select.select([f],[],[],.6)[0]:
   b=os.read(f,4096)
   if not b:break
   buf+=b
  s=buf.decode(errors='replace');print(s);print(s,file=log)
os.close(f)
