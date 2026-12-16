from pathlib import Path as P
import subprocess as sp,os,hashlib,gzip,re
os.chdir(P(__file__).resolve().parents[1]);base=P('out/noble-vt');sym={l.split()[1]:int(l.split()[0],16) for l in (base/'vmlinux.symvers').read_text().splitlines()};mods=list(P('out/persistent-root/yun/mod').glob('*.ko'))+list(P('out/persist-gpu/modules').glob('*.ko'))+list(P('out/panel-test').glob('*.ko'))+list(P('extracted/wireless').glob('*.ko'));assert len(mods)>=186
for m in mods:
 for l in sp.run(['modprobe','--show-exports',str(m.resolve())],capture_output=True,text=True).stdout.splitlines():
  c,n=l.split();sym.setdefault(n,int(c,16))
bad=[];total=0
for m in mods:
 for l in sp.check_output(['modprobe','--show-modversions',str(m.resolve())],text=True).splitlines():
  c,n=l.split();total+=1
  if sym.get(n)!=int(c,16):bad.append((m.name,n))
print('modules',len(mods),'references',total,'mismatch',len(bad));print(bad[:8]);assert not bad and total>8000
k=gzip.decompress((base/'arch/arm64/boot/Image.gz').read_bytes());assert b'yunluo@vt-lab' in k;print(re.search(rb'Linux version [0-9][^\x00\n]+',k)[0].decode())
