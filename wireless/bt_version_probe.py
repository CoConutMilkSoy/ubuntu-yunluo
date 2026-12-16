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
 if os.listdir('/sys/class/bluetooth'):raise SystemExit('refusing: controller already registered')
 if Path('/sys/class/net/wlan0/operstate').read_text().strip()!='up':raise SystemExit('Wi-Fi not up')
 fd=os.open('/dev/stpbt',os.O_RDWR|os.O_NOCTTY|os.O_NONBLOCK)
 try:
  time.sleep(.5);start=time.monotonic();buf=b''
  if os.write(fd,COMMAND)!=4:raise OSError('short write')
  while (left:=start+5-time.monotonic())>0:
   if not select.select([fd],[],[],left)[0]:break
   try:part=os.read(fd,2048)
   except BlockingIOError:continue
   if not part:raise EOFError('STP closed')
   buf+=part
   while (result:=decode(buf)) is not None:
    n,version=result;buf=buf[n:]
    if version is not None:
     print('HCI version=%d revision=%d LMP=%d manufacturer=%d subversion=%d'%version,'latency_ms=%.1f'%((time.monotonic()-start)*1000));return
  raise SystemExit('no matching response within 5s')
 finally:os.close(fd)
if __name__=='__main__':
 if sys.argv[1:]==['--self-test']:
  b=bytes.fromhex('04 0e 0c 01 01 10 00')+struct.pack('<BHBHH',9,2,9,70,3)
  for i in range(len(b)):assert decode(b[:i]) is None
  assert decode(b+b)==(15,(9,2,9,70,3));assert decode(bytes.fromhex('04 0e 04 01 03 0c 00'))==(7,None)
  try:decode(bytes.fromhex('04 0e 04 01 01 10 01'))
  except RuntimeError:pass
  else:raise AssertionError
  print('offline parser tests passed')
 elif sys.argv[1:]==['--run']:probe()
 else:raise SystemExit('use --self-test or --run')
