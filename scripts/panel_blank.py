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

panel=pathlib.Path('/sys/class/drm/card0-DSI-1')
if not choices or old[3] or (panel/'status').read_text().strip()!='connected':
 raise SystemExit('not an idle yunluo panel')
if old[7]:
 io(0xa2,'Q7I68s',0,0,crt,0,0,0,0,0,b'')
print('DSI after:',(panel/'enabled').read_text().strip())
os.close(fd)
