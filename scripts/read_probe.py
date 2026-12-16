from pathlib import Path
import time, os, tty, select, re, datetime
root=Path(__file__).resolve().parents[1]
pattern=re.compile(r'battery=(\d+)% voltage=(\d+)mV temperature=(-?\d+\.\d)C status=(Charging|Discharging|Not charging|Full) usb_online=([01])')
def device():
 for p in Path('/sys/class/tty').glob('ttyACM*'):
  for d in p.resolve().parents:
   try:
    if (d/'product').read_text().strip()=='yunluo-battery':return '/dev/'+p.name
   except FileNotFoundError:pass
end=time.monotonic()+120
while time.monotonic()<end:
 dev=device()
 if dev:break
 time.sleep(.3)
else:raise SystemExit('No yunluo-battery serial device')
fd=os.open(dev,os.O_RDWR|os.O_NOCTTY|os.O_NONBLOCK);tty.setraw(fd)
buf=b'';kernel=False;count=0
with (root/'logs/serial-probe.txt').open('a') as log:
 while time.monotonic()<end:
  if not select.select([fd],[],[],1)[0]:continue
  chunk=os.read(fd,4096)
  if not chunk:break
  buf+=chunk
  while b'\n' in buf:
   line,buf=buf.split(b'\n',1);s=line.decode(errors='replace').strip();print(s,flush=True);print(datetime.datetime.now().astimezone().isoformat(),s,file=log,flush=True)
   if s=='5.10.243-android12-9-gd92da041e3ad':kernel=True;continue
   m=pattern.fullmatch(s)
   if kernel and m and 0<=int(m[1])<=100 and 2500<=int(m[2])<=5000 and -30<=float(m[3])<=90:count+=1
   else:count=0
   kernel=False
   if count>=3:raise SystemExit(0)
raise SystemExit('No three complete native samples')
