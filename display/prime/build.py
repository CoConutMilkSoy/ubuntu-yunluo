from pathlib import Path as P
import os
os.chdir(P(__file__).resolve().parents[2]);d=P('display/prime');s=P('display/stress/tunnel.c').read_text();s=s[:s.index('int yun_read')]+s[s.index('int yun_scene'):s.index('int yun_frame')]+(d/'shared.c').read_text();assert 'glReadPixels' not in s;(d/'prime.c').write_text(s)
(d/'build-arm.sh').write_text(P('display/stress/build-arm.sh').read_text().replace('display/stress/tunnel.c','display/prime/prime.c').replace('tunnel','prime'))
s=P('display/stress/kms.py').read_text();s=s[:s.index('def find_touch')]+'''if not choices or old[3]:raise RuntimeError('No 60Hz panel or framebuffer busy')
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
''';(d/'primekms.py').write_text(s)
s=P('display/stress/stress.py').read_text().replace('libtunnel.so','libprime.so');s=s[:s.index('preview=sys.argv')]+'''if sys.argv[1:]!=['--show']:raise SystemExit('Use --show')
preview=False
'''+s[s.index('lib=C.CDLL'):];s=s.replace('lib.yun_frame.argtypes=[C.c_void_p,C.c_int];','');a=s.index('if preview:buf=');b=s.index('start=last=check');s=s[:a]+'''sys.path.insert(0,str(base));import primekms as kms
kms.allocate(lib);index=0
'''+s[b:];s=s.replace(' if preview:t=[0.,20.,40.][len(images)]','').replace(' if lib.yun_scene(t,layers):',' if lib.yun_begin(index) or lib.yun_scene(t,layers):');a=s.index(' if lib.yun_frame');b=s.index(' end=time.monotonic()',a);s=s[:a]+''' if lib.yun_present():raise RuntimeError('GPU finish error')
 kms.present(index);index^=1
'''+s[b:];s=s[:s.index(' if preview:\n  import hashlib')]+s[s.index(' if end-last>='):];s+="\nprint('completed KMS flips',kms.flips-1)\n";(d/'stress_prime.py').write_text(s)
