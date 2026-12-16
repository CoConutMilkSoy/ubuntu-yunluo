import os,struct as st,ctypes as C,fcntl,mmap,sys,time,select,pathlib
fd=os.open('/dev/dri/card0',os.O_RDWR)
def io(op,fmt,*args):
 b=bytearray(st.pack('<'+fmt,*args));fcntl.ioctl(fd,0xc0006400|(len(b)<<16)|op,b);return st.unpack('<'+fmt,b)
def arr(n):return (C.c_uint32*n)()
ptr=C.addressof
r=io(0xa0,'4Q8I',*([0]*12));cr=arr(r[5]);co=arr(r[6]);r=io(0xa0,'4Q8I',0,ptr(cr),ptr(co),0,0,r[5],r[6],0,*r[8:]);print('CRTC',list(cr),'connectors',list(co))
for cid in co:
 c=io(0xa7,'4Q12I',*([0]*8),cid,*([0]*7))
 if c[9]!=16 or c[11]!=1:continue
 modes=C.create_string_buffer(68*c[4]);enc=arr(c[6]);c=io(0xa7,'4Q12I',ptr(enc),ptr(modes),0,0,c[4],0,c[6],*c[7:]);break
else:raise RuntimeError('No DSI panel')
e=io(0xa6,'5I',enc[0],0,0,0,0);crt=next(x for i,x in enumerate(cr) if e[3] & (1<<i));choices=[]
for i in range(c[4]):
 m=modes.raw[i*68:i*68+68];v=st.unpack('<I10H3I32s',m);hz=v[0]*1000/(v[4]*v[9]);print('DSI',cid,'CRTC',crt,'mode',v[1],v[6],round(hz,2));
 if (v[1],v[6])==(1200,2000) and 58<hz<62:choices.append(m)
old=io(0xa1,'Q7I68s',0,0,crt,0,0,0,0,0,b'');print('active',old[7],'fb',old[3]);

def find_touch(sysroot,devroot):
 for event in sorted(sysroot.glob('event[0-9]*')):
  try: name=(event/'device/name').read_text().strip()
  except FileNotFoundError: continue
  if name=='NVTCapacitiveTouchScreen' and (devroot/event.name).exists():return devroot/event.name
 return None
if not choices or old[3] != 0:sys.exit('No 60 Hz mode or another framebuffer active')
w,h=1200,2000
_,_,_,_,handle,pitch,size=io(0xb2,'6IQ',h,w,32,0,0,0,0);assert size>=pitch*h and pitch>=4*w
fb=io(0xae,'7I',0,w,h,pitch,32,24,handle)[0];off=io(0xb3,'IIQ',handle,0,0)[2];buf=mmap.mmap(fd,size,offset=off)
buf[:pitch*h]=bytes(pitch*h)
ids=arr(1);ids[0]=cid;io(0xa2,'Q7I68s',ptr(ids),1,crt,fb,0,0,0,1,choices[0]);print('KMS enabled',flush=True)
import subprocess,pty,termios,signal
P=pathlib.Path
base=P(__file__).resolve().parent
# Drive the LCD first. Reapply the saved LED setting after the panel wakes.
time.sleep(.25)
bl=P('/sys/class/leds/lcd-backlight/brightness')
if bl.exists():
 target=int(bl.read_text());limit=int((bl.parent/'max_brightness').read_text())
 if target==0:target=limit//4
 if 1<target<=limit:
  try:bl.write_text(str(target*3//4));time.sleep(.15)
  finally:bl.write_text(str(target))
