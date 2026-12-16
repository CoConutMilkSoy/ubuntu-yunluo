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
def main():
 if os.listdir('/sys/class/bluetooth'):raise RuntimeError('already registered')
 chip=os.open('/dev/stpbt',os.O_RDWR|os.O_NONBLOCK|os.O_NOCTTY)
 master,slave=os.openpty();tty.setraw(slave);os.set_blocking(master,False)
 fcntl.ioctl(slave,termios.TIOCSETD,struct.pack('i',15))
 fcntl.ioctl(slave,0x400455cb,2);fcntl.ioctl(slave,0x400455c8,0)
 print('H4 registered',flush=True);tx=H4();rx=H4();counts=[0,0]
 last_tx=time.monotonic()
 while True:
  recent=time.monotonic()-last_tx<1.5
  ready,_,_=select.select([chip,master],[],[],.02 if recent else 1.)
  if chip not in ready:ready.append(chip)
  for src in ready:
   try:data=os.read(src,2048)
   except BlockingIOError:continue
   if not data:raise EOFError('transport closed')
   uplink=src==chip
   if sum(counts)<16:print('RX' if uplink else 'TX',len(data),round(time.monotonic(),3),flush=True)
   for pkt in (rx if uplink else tx).feed(data):
    write_frame(master if uplink else chip,pkt,not uplink);counts[int(uplink)]+=1
    if not uplink:last_tx=time.monotonic()
    if sum(counts) in (2,10,40,100):print('H4 tx/rx frames',*counts,flush=True)
if __name__=='__main__':
 if sys.argv[1:]==['--self-test']:
  frames=[bytes.fromhex(x) for x in ['01030c00','040e0401030c00','0201000300010203','0301000101','05010002000102']];raw=b''.join(frames)
  for i in range(len(raw)+1):
   h=H4();assert list(h.feed(raw[:i]))+list(h.feed(raw[i:]))==frames
  print('H4 split/coalescing checks passed:',len(raw)+1)
 elif sys.argv[1:]==['--run']:main()
 else:raise SystemExit('expected --self-test or --run')
