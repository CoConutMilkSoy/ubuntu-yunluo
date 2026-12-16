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
time.sleep(1)
bl=P('/sys/class/leds/lcd-backlight/brightness')
if bl.exists():
 target=int(bl.read_text());limit=int((bl.parent/'max_brightness').read_text())
 if target==0:target=limit//4
 if 1<target<=limit:
  try:bl.write_text(str(target*3//4));time.sleep(.15)
  finally:bl.write_text(str(target))
for mod in ['xiaomi_touch','nt36523_touch']:
 if not P('/sys/module',mod).exists():
  subprocess.run(['/usr/sbin/insmod',f'/lib/modules/{os.uname().release}/extra/{mod}.ko'],check=True)
spi=P('/sys/bus/spi/devices/spi0.0')
if not (spi/'driver').exists() and (spi/'modalias').read_text().strip()=='spi:NVT-ts-spi':
 P('/sys/bus/spi/drivers/NVT-ts/bind').write_text('spi0.0\n')
for _ in range(50):
 node=find_touch(P('/sys/class/input'),P('/dev/input'))
 if node:break
 time.sleep(.2)
if not node:raise RuntimeError('NVT input missing')
touch=os.open(node,os.O_RDONLY|os.O_NONBLOCK)
font=(base/'font.bin').read_bytes();assert len(font)==11400
cols,rows=60,35
cache={}
def draw(x,y,text,fg=0xffe8eef7,bg=0xff101822):
 if not 0<=y<h-39:return
 for c in text:
  if x<0 or x>w-20:break
  key=(c,fg,bg)
  if key not in cache:
   off=(ord(c if ' '<=c<='~' else '?')-32)*120
   cache[key]=[b''.join(st.pack('<I',fg if int.from_bytes(font[j:j+3],'big')&(1<<(23-i)) else bg) for i in range(20)) for j in range(off,off+120,3)]
  for k,line in enumerate(cache[key]):
   a=(y+k)*pitch+4*x;buf[a:a+80]=line
  x+=20
normal=['1234567890','qwertyuiop','asdfghjkl;','zxcvbnm,./', ['Shift','Sym','Ctrl','Esc','Tab','Space','Left','Right','Del','Enter']]
symbols=['!@#$%^&*()',"-_=+[]{}|~", "`'\":?<>/\\;",'1234567890',normal[4]]
shift=sym=ctrl=False
def keys():return symbols if sym else normal
def keyboard():
 for r,line in enumerate(keys()):
  for i,label in enumerate(line):
   if shift and len(label)==1:label=label.upper()
   color=0xff106653 if (label=='Enter' or label=='Shift' and shift or label=='Ctrl' and ctrl or label=='Sym' and sym) else 0xff26364a
   x,y=i*120,1400+r*120;block=st.pack('<I',color)*114
   for j in range(y+3,y+117):
    a=j*pitch+(x+3)*4;buf[a:a+456]=block
   draw(x+60-10*len(label),y+40,label,bg=color)
def press(x,y):
 global shift,sym,ctrl
 if not (0<=x<w and 1400<=y<h):return
 k=keys()[(y-1400)//120][x//120]
 if k=='Shift':shift=not shift
 elif k=='Sym':sym=not sym
 elif k=='Ctrl':ctrl=not ctrl
 else:
  val={'Space':' ','Tab':'\t','Esc':'\x1b','Del':'\x7f','Enter':'\r','Left':'\x02','Right':'\x06'}.get(k,k.upper() if shift else k)
  if ctrl and val.isalpha():val=chr(ord(val.upper())&31)
  os.write(master,val.encode());shift=ctrl=False
 keyboard()
keyboard();lines=[' '*cols for _ in range(rows)];prev=[None]*rows;cx=cy=0;esc=0
def start_login():
 child,device=pty.fork()
 if child==0:
  try:
   os.chdir('/')
   fcntl.ioctl(0,termios.TIOCSWINSZ,st.pack('HHHH',rows,cols,0,0))
   os.execve('/usr/bin/login',['login'],{'TERM':'dumb','PATH':'/usr/local/bin:/usr/bin:/bin','LANG':'C.UTF-8'})
  finally:os._exit(127)
 return child,device
pid,master=start_login()
def output(data):
 global cx,cy,esc
 for c in data.decode('utf8','replace'):
  if esc:
   if esc==1 and c=='[':esc=2
   elif esc==1 or '@'<=c<='~':esc=0
   continue
  if c=='\x1b':esc=1;continue
  if c=='\r':cx=0
  elif c=='\n':cy+=1
  elif c=='\b':cx=max(0,cx-1)
  elif c=='\t':cx=min(cols-1,(cx//8+1)*8)
  elif c.isprintable():
   if cx>=cols:cy+=1;cx=0
   if cy>=rows:lines.pop(0);lines.append(' '*cols);cy=rows-1
   lines[cy]=lines[cy][:cx]+c+lines[cy][cx+1:];cx+=1
  if cy>=rows:lines.pop(0);lines.append(' '*cols);cy=rows-1
 for i,line in enumerate(lines):
  if prev[i]!=line:draw(0,i*40,line);prev[i]=line
slot=0;xy={};active=set();down=False
print('Local login ready',node,flush=True)
try:
 while True:
  ready,_,_=select.select([master,touch],[],[])
  if master in ready:
   try:b=os.read(master,8192)
   except OSError as err:
    if err.errno!=5:raise
    b=b''
   if not b:
    os.close(master);os.waitpid(pid,0)
    lines=[' '*cols for _ in range(rows)];prev=[None]*rows;cx=cy=esc=0
    shift=sym=ctrl=False;active.clear();xy.clear();down=False
    output(b'');keyboard();time.sleep(1)
    pid,master=start_login()
    print('Local login restarted; display retained',flush=True)
    continue
   output(b)
  if touch in ready:
   for _,_,t,k,v in st.iter_unpack('<qqHHi',os.read(touch,1536)):
    if t==3:
     if k==47:slot=v
     elif k==57:
      if v<0:active.discard(slot)
      else:active.add(slot)
     elif k in (53,54):xy.setdefault(slot,{})[k]=v
    elif t==1 and k==330 and v==0:active.clear()
    elif t==0 and k==0:
     if not active:down=False
     elif not down and len(active)==1:
      pos=xy.get(next(iter(active)),{})
      if 53 in pos and 54 in pos:down=True;press(w-1-pos[53],h-1-pos[54])
finally:
 buf[:pitch*h]=bytes(pitch*h);os.close(master);os.close(touch);buf.close();os.close(fd)
