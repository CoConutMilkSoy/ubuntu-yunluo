import os,time,select,re
from pathlib import Path as P
if os.listdir('/sys/class/bluetooth') or P('/sys/class/net/wlan0/operstate').read_text().strip()!='up':raise SystemExit('busy or Wi-Fi down')
def irq():
 lines=P('/proc/interrupts').read_text().splitlines();n=len(lines[0].split());out={}
 for l in lines:
  if 'mtk btif' in l:out[l.split('mtk btif')[-1].strip()]=sum(map(int,l.split()[1:1+n]))
 return out
f=os.open('/dev/stpbt',os.O_RDWR|os.O_NONBLOCK|os.O_NOCTTY)
try:
 time.sleep(.4);start=time.monotonic();buf=b'';base=irq();print('baseline',base)
 for op in [0x1001,0x1003,0x1001]:
  if os.write(f,bytes([1,op&255,op>>8,0]))!=4:raise OSError('short write')
  t=time.monotonic();print('query',hex(op),round(t-start,3))
  for delay in [.05,.4,1.2]:
   while (left:=t+delay-time.monotonic())>0:
    if not select.select([f],[],[],left)[0]:break
    try:part=os.read(f,2048)
    except BlockingIOError:continue
    if not part:raise EOFError()
    buf+=part
    while len(buf)>=3 and len(buf)>=buf[2]+3:
     if buf[0]!=4:raise ValueError('not H4 event')
     n=buf[2]+3;p,buf=buf[:n],buf[n:]
     if p[1]==14 and n>=7:print('completion',hex(int.from_bytes(p[4:6],'little')),'status',p[6],round(time.monotonic()-start,3))
   print('elapsed',delay,'delta',{k:v-base[k] for k,v in irq().items() if k in base})
finally:os.close(f)
