import os,time,select
from pathlib import Path
if os.listdir('/sys/class/bluetooth') or Path('/sys/class/net/wlan0/operstate').read_text().strip()!='up':raise SystemExit('busy or Wi-Fi down')
f=os.open('/dev/stpbt',os.O_RDWR|os.O_NONBLOCK|os.O_NOCTTY)
try:
 time.sleep(.5);start=time.monotonic();buf=b'';total=events=0
 for op in [0x1001,0x1003]:
  if os.write(f,bytes([1,op&255,op>>8,0]))!=4:raise OSError('short write')
  print('local query',hex(op),round(time.monotonic()-start,3))
  end=time.monotonic()+2
  while (left:=end-time.monotonic())>0:
   if not select.select([f],[],[],left)[0]:break
   try:part=os.read(f,2048)
   except BlockingIOError:continue
   if not part:raise EOFError()
   total+=len(part);buf+=part
   while len(buf)>=3:
    if buf[0]!=4:raise ValueError('non-event')
    n=buf[2]+3
    if len(buf)<n:break
    p,buf=buf[:n],buf[n:];events+=1
    if p[1]==14 and n>=7:print('completion',hex(int.from_bytes(p[4:6],'little')),'status',p[6],round(time.monotonic()-start,3))
    else:print('other event length',n)
 print('received bytes',total,'events',events,'partial bytes',len(buf))
finally:os.close(f)
