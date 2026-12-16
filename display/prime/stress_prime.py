from pathlib import Path as P
import ctypes as C,time,sys,statistics,os
base=P(__file__).resolve().parent
if sys.argv[1:]!=['--show']:raise SystemExit('Use --show')
preview=False
lib=C.CDLL(str(base/('../../out/libtunnel-host.so' if preview else 'libprime.so')))
font=(base/('../font.bin' if preview else 'font.bin')).read_bytes();assert len(font)==11400
if lib.yun_init(font,int(preview)):raise SystemExit('Renderer rejected')
lib.yun_scene.argtypes=[C.c_float,C.c_int];lib.yun_text.restype=lib.yun_rect.restype=None
zones={p.joinpath('type').read_text().strip():p/'temp' for p in P('/sys/class/thermal').glob('thermal_zone*')}
def sensors():
 if preview:return 34.,33.,26.
 s,g,b=int(zones['soc_max'].read_text())/1000,max(int(zones[k].read_text()) for k in ['gpu1','gpu2'])/1000,int(P('/sys/class/power_supply/battery/temp').read_text())/10
 if not (0<s<65 and 0<g<65 and 0<b<40) or int(P('/sys/module/yun_guard/parameters/level').read_text())!=0 or int(P('/sys/module/yun_guard/parameters/read_error').read_text())!=0:raise SystemExit('thermal stop: '+str((s,g,b)))
 return s,g,b
s,g,b=sensors()
sys.path.insert(0,str(base));import primekms as kms
kms.allocate(lib);index=0
start=last=check=time.monotonic();frames=0;fps=ms=0.;periods=[];images=[]
while True:
 now=time.monotonic();t=now-start

 if t>=60:break
 if now>=check:s,g,b=sensors();check=now+.4
 stage=int(t//20);layers=[3,7,12][stage]
 if lib.yun_begin(index) or lib.yun_scene(t,layers):raise RuntimeError('shader error')
 lib.yun_rect(24,36,1152,152,0xff09131f)
 for j,line in enumerate([f'YUNLUO / NEON ORBIT    {layers:02d} LAYERS   {t:04.1f}s / 60s',f'{fps:5.1f} FPS   {ms:6.1f} ms/frame    1200 x 2000',f'SoC {s:.1f} C    GPU {g:.1f} C    BAT {b:.1f} C']):lib.yun_text(48,48+44*j,line.encode(),0xff62ffe3 if j==1 else 0xffeff5ff,0xff09131f)
 if lib.yun_present():raise RuntimeError('GPU finish error')
 kms.present(index);index^=1
 end=time.monotonic();frames+=1;periods.append((stage,end-now))
 if end-last>=.5:
  fps=frames/(end-last);ms=1000/fps;print(f'{t:.2f}s level={stage+1} fps={fps:.2f} ms={ms:.2f} soc={s} gpu={g} bat={b}',flush=True);last=end;frames=0
for n in range(3):
 a=[x for i,x in periods if i==n]
 if a and not preview:print('level',n+1,'fps',round(len(a)/sum(a),2),'p95_ms',round(sorted(a)[int(.95*(len(a)-1))]*1000,1))

print('completed KMS flips',kms.flips-1)
