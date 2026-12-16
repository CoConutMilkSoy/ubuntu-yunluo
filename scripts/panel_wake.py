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
if '--show' not in sys.argv:sys.exit(0)
def find_touch(sysroot,devroot):
 for event in sorted(sysroot.glob('event[0-9]*')):
  try: name=(event/'device/name').read_text().strip()
  except FileNotFoundError: continue
  if name=='NVTCapacitiveTouchScreen' and (devroot/event.name).exists():return devroot/event.name
 return None
assert choices and not old[7]
w,h=1200,2000
_,_,_,_,handle,pitch,size=io(0xb2,'6IQ',h,w,32,0,0,0,0);assert size>=pitch*h and pitch>=4*w
fb=io(0xae,'7I',0,w,h,pitch,32,24,handle)[0];off=io(0xb3,'IIQ',handle,0,0)[2];buf=mmap.mmap(fd,size,offset=off)
row=b''.join(st.pack('<I',x)*(w//6) for x in (0xffdc3545,0xffffb52e,0xff2cbf70,0xff22b7d8,0xff3658c9,0xff9848bc));
for j in range(h):buf[j*pitch:j*pitch+w*4]=row
ids=arr(1);ids[0]=cid;io(0xa2,'Q7I68s',ptr(ids),1,crt,fb,0,0,0,1,choices[0]);print('KMS enabled',flush=True)
def cross(point,erase=False):
 if point is None:return
 x,y=point
 left,right=max(0,x-2)*4,min(w,x+3)*4
 stripe=row[left:right] if erase else b'\xff'*(right-left)
 for offset in range(0,h*pitch,pitch):
  buf[offset+left:offset+right]=stripe
 line=row if erase else b'\xff'*(4*w)
 for j in range(max(0,y-2),min(h,y+3)):
  buf[j*pitch:j*pitch+w*4]=line

try:
 time.sleep(1)
 spi=pathlib.Path('/sys/bus/spi/devices/spi0.0')
 if not (spi/'driver').exists() and (spi/'modalias').read_text().strip()=='spi:NVT-ts-spi' and pathlib.Path('/sys/class/drm/card0-DSI-1/enabled').read_text().strip()=='enabled':
  pathlib.Path('/sys/bus/spi/drivers/NVT-ts/bind').write_text('spi0.0\n')
 for _ in range(40):
  touch_path=find_touch(pathlib.Path('/sys/class/input'),pathlib.Path('/dev/input'))
  if touch_path:break
  time.sleep(.25)
 if not touch_path:raise RuntimeError('Touch device missing after panel enable')
 print('touch device:',touch_path,flush=True)
 touch=os.open(touch_path,os.O_RDONLY|os.O_NONBLOCK)
 end=time.monotonic()+150
 slot=0; coords={}; active={}; previous=None; count=0
 while time.monotonic()<end:
  if not select.select([touch],[],[],1)[0]:continue
  for _,_,t,k,v in st.iter_unpack('<qqHHi',os.read(touch,24*64)):
   if t==3:
    if k==47:slot=v
    elif k==57:
     if v<0:active.pop(slot,None)
     else:active[slot]=v
    elif k in (53,54):coords.setdefault(slot,{})[k]=v
   elif t==1 and k==330 and not v:active.clear()
   elif t==0 and k==0:
    xy=coords.get(next(iter(active),None),{})
    point=None
    if 53 in xy and 54 in xy and 0<=xy[53]<w and 0<=xy[54]<h:
     point=(w-1-xy[53],h-1-xy[54])
    if point!=previous:
     cross(previous,True);cross(point);previous=point;count+=1
     if count==1 or count%60==0:print("updates",count,flush=True)
 print('updates',count)
finally:
 io(0xa2,'Q7I68s',0,0,crt,0,0,0,0,0,b'');buf.close();os.close(fd)
