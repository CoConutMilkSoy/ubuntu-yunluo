#!/usr/bin/python3
"""Temporary MTK STP H4 bridge. Does not scan, advertise or pair devices."""
import os,fcntl,tty,termios,struct,select,time,sys
class H4:
 def __init__(self):self.data=bytearray()
 def feed(self,data):
  self.data.extend(data)
  while self.data:
   kind=self.data[0];header={1:4,2:5,3:4,4:3,5:5}.get(kind)
   if not header:raise ValueError('unexpected H4 type')
   if len(self.data)<header:return
   n=int.from_bytes(self.data[3:5],'little') if kind in (2,5) else self.data[header-1]
   if kind==5:n &= 0x3fff
   if n>4096:raise ValueError('oversized frame')
   if len(self.data)<n+header:return
   yield bytes(self.data[:n+header]);del self.data[:n+header]
def write_frame(fd,b,atomic):
 end=time.monotonic()+2
 while b:
  try:n=os.write(fd,b)
  except BlockingIOError:
   if time.monotonic()>end:raise TimeoutError('STP busy')
   time.sleep(.01);continue
  if not n or (atomic and n!=len(b)):raise OSError('short frame write')
  b=b[n:]
def summary(pkt,rx):
 if not rx and pkt[0]==1 and len(pkt)>=4:
  return 'TX op=%04x'%int.from_bytes(pkt[1:3],'little')
 if rx and pkt[0]==4 and len(pkt)>=7:
  if pkt[1]==14:return 'complete op=%04x status=%02x'%(int.from_bytes(pkt[4:6],'little'),pkt[6])
  if pkt[1]==15:return 'status op=%04x status=%02x'%(int.from_bytes(pkt[5:7],'little'),pkt[3])
 return None
def sync_quirk(pkt):
 # MT6631: Read Local Extended Features, success, page 2 only.
 # Linux 5.10 hci_core.h: lmp_sync_train_capable = features[2][0] & 0x04
 if (len(pkt)==17 and pkt[:3]==b'\x04\x0e\x0e' and
     pkt[4:8]==b'\x04\x10\x00\x02' and pkt[8]>=2 and pkt[9]&4):
  return pkt[:9]+bytes([pkt[9]&0xfb])+pkt[10:]
 return pkt
def main():
 if os.listdir('/sys/class/bluetooth'):raise RuntimeError('already registered')
 master,slave=os.openpty();tty.setraw(slave);os.set_blocking(master,False)
 fcntl.ioctl(slave,termios.TIOCSETD,struct.pack('i',15))
 fcntl.ioctl(slave,0x400455cb,2)
 tx=H4();rx=H4();counts=[0,0]
 chip=os.open('/dev/stpbt',os.O_RDWR|os.O_NONBLOCK|os.O_NOCTTY)
 start=time.monotonic()
 fcntl.ioctl(slave,0x400455c8,0)
 while True:
  ready,_,_=select.select([chip,master],[],[],10)
  for src in ready:
   try:data=os.read(src,2048)
   except BlockingIOError:continue
   if not data:raise EOFError('transport closed')
   uplink=src==chip
   for pkt in (rx if uplink else tx).feed(data):
    if uplink:
     fixed=sync_quirk(pkt)
     if fixed!=pkt:print("MT6631 sync train quirk applied",flush=True)
     pkt=fixed
    write_frame(master if uplink else chip,pkt,not uplink)
    counts[int(uplink)]+=1
    if sum(counts)<=180:
     item=summary(pkt,uplink)
     if item:print(item,round((time.monotonic()-start)*1000,2),flush=True)
if __name__=='__main__':
 if sys.argv[1:]==['--self-test']:
  frames=[bytes.fromhex(x) for x in ['01030c00','040e0401030c00','0201000300010203','0301000101','05010002000102']];raw=b''.join(frames)
  for i in range(len(raw)+1):
   h=H4();assert list(h.feed(raw[:i]))+list(h.feed(raw[i:]))==frames
  print('H4 split/coalescing checks passed:',len(raw)+1)
 elif sys.argv[1:]==['--run']:main()
 else:raise SystemExit('expected --self-test or --run')
