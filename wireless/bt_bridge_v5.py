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
 master,slave=os.openpty();tty.setraw(slave);os.set_blocking(master,False)
 fcntl.ioctl(slave,termios.TIOCSETD,struct.pack('i',15))
 fcntl.ioctl(slave,0x400455cb,0)
 tx=H4();rx=H4();counts=[0,0]
 fcntl.ioctl(slave,0x400455c8,0)
 if not select.select([master],[],[],3)[0]:raise TimeoutError('no initial HCI request')
 first=os.read(master,2048)
 if first!=bytes.fromhex('01031000'):raise RuntimeError('unexpected first HCI command')
 chip=os.open('/dev/stpbt',os.O_RDWR|os.O_NONBLOCK|os.O_NOCTTY)
 start=time.monotonic()
 write_frame(chip,first,True)
 counts[0]=1
 print('first TX elapsed_ms',round((time.monotonic()-start)*1000,3),flush=True)
 while True:
  ready,_,_=select.select([chip,master],[],[],10)
  for src in ready:
   try:data=os.read(src,2048)
   except BlockingIOError:continue
   if not data:raise EOFError('transport closed')
   uplink=src==chip
   for pkt in (rx if uplink else tx).feed(data):
    write_frame(master if uplink else chip,pkt,not uplink)
    counts[int(uplink)]+=1
    if sum(counts)<=12:print('RX' if uplink else 'TX',len(pkt),'elapsed_ms',round((time.monotonic()-start)*1000,2),flush=True)
if __name__=='__main__':
 if sys.argv[1:]==['--self-test']:
  frames=[bytes.fromhex(x) for x in ['01030c00','040e0401030c00','0201000300010203','0301000101','05010002000102']];raw=b''.join(frames)
  for i in range(len(raw)+1):
   h=H4();assert list(h.feed(raw[:i]))+list(h.feed(raw[i:]))==frames
  print('H4 split/coalescing checks passed:',len(raw)+1)
 elif sys.argv[1:]==['--run']:main()
 else:raise SystemExit('expected --self-test or --run')
