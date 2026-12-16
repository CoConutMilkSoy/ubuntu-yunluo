import os,select,time,threading
from pathlib import Path
if os.listdir('/sys/class/bluetooth') or Path('/sys/class/net/wlan0/operstate').read_text().strip()!='up':raise SystemExit('busy or Wi-Fi down')
f=os.open('/dev/stpbt',os.O_RDWR|os.O_NONBLOCK|os.O_NOCTTY)
ready=threading.Event()
def listen():
 ready.set();end=time.monotonic()+3;buf=b''
 while (left:=end-time.monotonic())>0:
  if not select.select([f],[],[],left)[0]:break
  try:x=os.read(f,2048)
  except BlockingIOError:continue
  if not x:break
  buf+=x
  while len(buf)>=3:
   if buf[0]!=4:raise ValueError('not H4 event')
   n=3+buf[2]
   if len(buf)<n:break
   pkt,buf=buf[:n],buf[n:]
   if pkt[1]==14 and n>=7:print('completion',hex(int.from_bytes(pkt[4:6],'little')),pkt[6],round(time.monotonic()-t,3))
 print('partial bytes',len(buf))
try:
 t=time.monotonic();th=threading.Thread(target=listen);th.start();ready.wait();time.sleep(.3)
 for wait in [.25,.65,0]:
  print('local version request',round(time.monotonic()-t,3));assert os.write(f,bytes.fromhex('01011000'))==4;time.sleep(wait)
 th.join()
finally:os.close(f)
