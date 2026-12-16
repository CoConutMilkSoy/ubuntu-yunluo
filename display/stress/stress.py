from pathlib import Path as P
import ctypes as C,time,sys,statistics,os
base=P(__file__).resolve().parent
preview=sys.argv[1:]==['--preview']
if not preview and sys.argv[1:]!=['--show']:raise SystemExit('Specify --show or --preview')
lib=C.CDLL(str(base/('../../out/libtunnel-host.so' if preview else 'libtunnel.so')))
font=(base/('../font.bin' if preview else 'font.bin')).read_bytes();assert len(font)==11400
if lib.yun_init(font,int(preview)):raise SystemExit('Renderer rejected')
lib.yun_scene.argtypes=[C.c_float,C.c_int];lib.yun_frame.argtypes=[C.c_void_p,C.c_int];lib.yun_text.restype=lib.yun_rect.restype=None
zones={p.joinpath('type').read_text().strip():p/'temp' for p in P('/sys/class/thermal').glob('thermal_zone*')}
def sensors():
 if preview:return 34.,33.,26.
 s,g,b=int(zones['soc_max'].read_text())/1000,max(int(zones[k].read_text()) for k in ['gpu1','gpu2'])/1000,int(P('/sys/class/power_supply/battery/temp').read_text())/10
 if not (0<s<65 and 0<g<65 and 0<b<40) or int(P('/sys/module/yun_guard/parameters/level').read_text())!=0 or int(P('/sys/module/yun_guard/parameters/read_error').read_text())!=0:raise SystemExit('thermal stop: '+str((s,g,b)))
 return s,g,b
s,g,b=sensors()
if preview:buf=bytearray(9600000);pitch=4800
else:
 sys.path.insert(0,str(base));from kms import buf,pitch
ptr=(C.c_char*len(buf)).from_buffer(buf);start=last=check=time.monotonic();frames=0;fps=ms=0.;periods=[];images=[]
while True:
 now=time.monotonic();t=now-start
 if preview:t=[0.,20.,40.][len(images)]
 if t>=60:break
 if now>=check:s,g,b=sensors();check=now+.4
 stage=int(t//20);layers=[3,7,12][stage]
 if lib.yun_scene(t,layers):raise RuntimeError('shader error')
 lib.yun_rect(24,36,1152,152,0xff09131f)
 for j,line in enumerate([f'YUNLUO / NEON ORBIT    {layers:02d} LAYERS   {t:04.1f}s / 60s',f'{fps:5.1f} FPS   {ms:6.1f} ms/frame    1200 x 2000',f'SoC {s:.1f} C    GPU {g:.1f} C    BAT {b:.1f} C']):lib.yun_text(48,48+44*j,line.encode(),0xff62ffe3 if j==1 else 0xffeff5ff,0xff09131f)
 if lib.yun_frame(ptr,pitch):raise RuntimeError('readback error')
 end=time.monotonic();frames+=1;periods.append((stage,end-now))
 if preview:
  import hashlib
  images.append(hashlib.sha256(buf[1200*4*200:]).hexdigest());assert len(set(buf[1200*4*200::4804]))>16
  if len(images)==3:assert len(set(images))==3;print('PASS: 3 distinct full-resolution frames');break
 if end-last>=.5:
  fps=frames/(end-last);ms=1000/fps;print(f'{t:.2f}s level={stage+1} fps={fps:.2f} ms={ms:.2f} soc={s} gpu={g} bat={b}',flush=True);last=end;frames=0
for n in range(3):
 a=[x for i,x in periods if i==n]
 if a and not preview:print('level',n+1,'fps',round(len(a)/sum(a),2),'p95_ms',round(sorted(a)[int(.95*(len(a)-1))]*1000,1))
