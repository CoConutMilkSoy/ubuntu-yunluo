import os,select,time
from pathlib import Path
if os.listdir('/sys/class/bluetooth') or Path('/sys/class/net/wlan0/operstate').read_text().strip()!='up':raise SystemExit('busy or Wi-Fi down')
f=os.open('/dev/stpbt',os.O_RDWR|os.O_NONBLOCK|os.O_NOCTTY)
try:
 start=time.monotonic();buf=b'';seq=[0x1001,0x1003,0x1002,0x1001,0x1003,0x1002];events=[]
 for i,op in enumerate(seq):
  t=time.monotonic();assert os.write(f,bytes([1,op&255,op>>8,0]))==4;print('query',hex(op),round(t-start,4))
  end=t+([.012,.012,.012,.12,.012,1.0][i])
  while (left:=end-time.monotonic())>0 and select.select([f],[],[],left)[0]:
   try:part=os.read(f,2048)
   except BlockingIOError:continue
   if not part:raise EOFError
   buf+=part
   while len(buf)>=3 and len(buf)>=buf[2]+3:
    n=buf[2]+3;p,buf=buf[:n],buf[n:];assert p[0]==4
    if p[1]==14 and n>=7:
     reply=int.from_bytes(p[4:6],'little');events.append(reply);print('reply',hex(reply),'status',p[6],'credits',p[3],round(time.monotonic()-start,4))
 print('total',len(events),'ordered',events==seq[:len(events)])
finally:os.close(f)
