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

if not choices or old[3]:raise RuntimeError('No 60Hz panel or framebuffer busy')
ids=arr(1);ids[0]=cid
frames=[]
def allocate(lib):
 for index in range(2):
  _,_,_,_,handle,pitch,size=io(0xb2,'6IQ',2000,1200,32,0,0,0,0)
  if size<pitch*2000 or pitch<4800:raise RuntimeError('invalid stride')
  fb=io(0xae,'7I',0,1200,2000,pitch,32,24,handle)[0]
  prime=io(0x2d,'IIi',handle,os.O_CLOEXEC|os.O_RDWR,-1)[2]
  try:
   if lib.yun_import(index,prime,pitch):raise RuntimeError('DMA-BUF import failed')
  finally:os.close(prime)
  frames.append(fb);print('PRIME XRGB8888 linear',index,fb,pitch)
flips=0
def present(index):
 global flips
 if not flips:
  io(0xa2,'Q7I68s',ptr(ids),1,crt,frames[index],0,0,0,1,choices[0]);flips=1;return
 io(0xb0,'4IQ',crt,frames[index],1,0,flips)
 if not select.select([fd],[],[],2)[0]:raise TimeoutError('no flip event')
 ev=os.read(fd,4096)
 if len(ev)<32 or st.unpack_from('<IIQ',ev)!=(2,32,flips):raise RuntimeError('invalid KMS flip event')
 flips+=1
