import os,select,time
from pathlib import Path
if os.listdir('/sys/class/bluetooth') or Path('/sys/class/net/wlan0/operstate').read_text().strip()!='up':raise SystemExit('busy or Wi-Fi down')
f=os.open('/dev/stpbt',os.O_RDWR|os.O_NONBLOCK|os.O_NOCTTY)
try:
 start=time.monotonic();buf=b''
 for pause,op in [(0,0x1001),(.008,0x1003),(.008,0x1001),(.3,0x1003),(.008,0x1001)]:
  time.sleep(pause);t=time.monotonic();assert os.write(f,bytes([1,op&255,op>>8,0]))==4;print('local query',hex(op),round(t-start,4))
  while (left:=t+.075-time.monotonic())>0 and select.select([f],[],[],left)[0]:
   try:part=os.read(f,2048)
   except BlockingIOError:continue
   if not part:break
   buf+=part
   while len(buf)>=3 and len(buf)>=buf[2]+3:
    n=buf[2]+3;p,buf=buf[:n],buf[n:];assert p[0]==4
    if p[1]==14 and n>=7:print('completion',hex(int.from_bytes(p[4:6],'little')),p[6],round(time.monotonic()-start,4))
finally:os.close(f)
