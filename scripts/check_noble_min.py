import pathlib,subprocess,re,gzip
P=pathlib.Path
k=gzip.decompress(P('out/noble-min/arch/arm64/boot/Image.gz').read_bytes());print(re.search(rb'Linux version 5[^\x00\n]+',k)[0].decode());assert b'yunluo@noble-lab' in k
sym={v[1]:int(v[0],16) for l in open('out/noble-min/vmlinux.symvers') if (v:=l.split())}
mods=list(P('out/guard-root/yun/mod').glob('*.ko'));bad=[];unknown=set();cnt=0
for m in mods:
 for l in subprocess.check_output(['modprobe','--show-modversions',str(m.resolve())],text=True).splitlines():
  crc,name=l.split()
  if name not in sym:unknown.add(name)
  elif int(crc,16)!=sym[name]:bad.append((m.name,name))
  else:cnt+=1
print('modules',len(mods),'kernel CRC match',cnt,'mismatch',len(bad),'not in vmlinux',len(unknown));print(bad[:4]);print(sorted(unknown)[:4]);assert not bad and cnt>0
for m in mods:
 for l in subprocess.run(['modprobe','--show-exports',str(m.resolve())],capture_output=True,text=True).stdout.splitlines():
  crc,name=l.split();sym[name]=int(crc,16)
missing=set();total=0
for m in mods:
 for l in subprocess.check_output(['modprobe','--show-modversions',str(m.resolve())],text=True).splitlines():
  crc,name=l.split();total+=1
  if sym.get(name)!=int(crc,16):missing.add(name)
print('all references',total,'unresolved or incompatible',len(missing),sorted(missing)[:8]);assert not missing
