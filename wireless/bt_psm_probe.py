#!/usr/bin/python3
"""Single local Read Local Version Information over STP. No discovery or pairing."""
import os,select,struct,sys,time
from pathlib import Path
COMMAND=bytes.fromhex('01 01 10 00')
def decode(b):
 if len(b)<3:return None
 if b[0]!=4:raise ValueError('not an H4 event')
 n=b[2]+3
 if len(b)<n:return None
 if b[1]!=14 or n<7 or b[4:6]!=COMMAND[1:3]:return (n,None)
 if b[6]:raise RuntimeError('controller status %d'%b[6])
 if n!=15:raise ValueError('invalid version response length')
 return n,struct.unpack_from('<BHBHH',b,7)
def probe():
 for delay in (0,10,25,40,85,0):
  if os.listdir('/sys/class/bluetooth') or Path('/sys/class/net/wlan0/operstate').read_text().strip()!='up':raise SystemExit('busy or Wi-Fi down')
  time.sleep(.4)
  f=os.open('/dev/stpbt',os.O_RDWR|os.O_NOCTTY|os.O_NONBLOCK)
  try:
   opened=time.monotonic()
   if delay:time.sleep(delay/1000)
   start=time.monotonic();buf=b'';result=None
   if os.write(f,COMMAND)!=4:raise OSError('short write')
   while (left:=start+1.5-time.monotonic())>0:
    if not select.select([f],[],[],left)[0]:break
    try:x=os.read(f,2048)
    except BlockingIOError:continue
    if not x:raise EOFError()
    buf+=x
    while (evt:=decode(buf)) is not None:
     n,v=evt;buf=buf[n:]
     if v is not None:result=round((time.monotonic()-start)*1000,3);break
    if result is not None:break
   print('delay_ms',round((start-opened)*1000,3),'reply_ms',result,'partial',len(buf),flush=True)
  finally:os.close(f)
if __name__=='__main__':
 if sys.argv[1:]==['--self-test']:
  b=bytes.fromhex('04 0e 0c 01 01 10 00')+struct.pack('<BHBHH',9,2,9,70,3)
  for i in range(len(b)):assert decode(b[:i]) is None
  assert decode(b+b)==(15,(9,2,9,70,3));assert decode(bytes.fromhex('04 0e 04 01 03 0c 00'))==(7,None)
  try:decode(bytes.fromhex('04 0e 04 01 01 10 01'))
  except RuntimeError:pass
  else:raise AssertionError
  print('offline parser tests passed')
 elif len(sys.argv)==1:probe()
 else:raise SystemExit('use --self-test or --run')
