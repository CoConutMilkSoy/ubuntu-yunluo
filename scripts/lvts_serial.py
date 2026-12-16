import os,tty,time,select,base64,hashlib,sys
from pathlib import Path as P
os.chdir(P(__file__).resolve().parents[1]);assert P('/sys/bus/usb/devices/1-2/product').read_text().strip()=='yunluo-console';assert P('/sys/bus/usb/devices/1-2').resolve() in P('/sys/class/tty/ttyACM0').resolve().parents
fd=os.open('/dev/ttyACM0',os.O_RDWR|os.O_NOCTTY|os.O_NONBLOCK);tty.setraw(fd)
def send(b):
 while b:
  if not select.select([],[fd],[],5)[1]:raise TimeoutError()
  b=b[os.write(fd,b):]
def recv(mark,t=8):
 buf=b'';end=time.monotonic()+t
 while mark not in buf:
  if time.monotonic()>end:raise TimeoutError(buf[-150:])
  if select.select([fd],[],[],.25)[0]:
   try:x=os.read(fd,4096)
   except BlockingIOError:continue
   if not x:raise EOFError()
   buf+=x
 s=buf.decode(errors='replace');print(s[-1200:],flush=True);open('logs/lvts-native.txt','a').write(s);return s
def cmd(s):
 send((s+"; echo END''LVTS\r").encode());return recv(b'ENDLVTS')
send(b'\r');recv(b'yunluo# ');time.sleep(.2)
if __name__=='__main__':
 mode=sys.argv[1];data=P('out/soc_temp_lvts.ko').read_bytes();sha=hashlib.sha256(data).hexdigest();assert sha=='764edb26c6ee974401fec8ba8231a54da0b20ffb6a357bee58f4634fc559322b'
 s=cmd('uname -r; /yun/battery; grep ^soc_temp_lvts /proc/modules; ls -ld /tmp; command -v base64; command -v sha256sum');assert '5.10.243-android12-9-gd92da041e3ad' in s
 if mode=='upload':
  payload=base64.encodebytes(data);n=payload.count(b'\n');send(f"stty -echo; echo START''RX; head -n {n} | base64 -d >/tmp/soc_temp_lvts.ko; stty echo; sha256sum /tmp/soc_temp_lvts.ko; echo DONE''RX\r".encode());recv(b'STARTRX');send(payload);assert sha in recv(b'DONERX',25)
 if mode=='load':
  assert sha in cmd('sha256sum /tmp/soc_temp_lvts.ko');cmd('if ! test -d /sys/module/soc_temp_lvts; then insmod /tmp/soc_temp_lvts.ko; echo rc=$?; fi');cmd('cat /sys/class/thermal/thermal_zone0/temp; dmesg | grep -i lvts | tail -10')
