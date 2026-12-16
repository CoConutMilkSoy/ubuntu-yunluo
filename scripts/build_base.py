from pathlib import Path
import os,subprocess,gzip,hashlib,shutil
os.chdir(Path(__file__).resolve().parents[1])
r=Path('initramfs');m=Path('modules');bb=Path('toolchains/bb/bin/busybox')
assert bb.read_bytes()[18:20]==b'\xb7\x00'
for d in ['bin','dev','sys','proc','config','tmp','lib/modules']:(r/d).mkdir(exist_ok=True,parents=True)
shutil.copy(bb,r/'bin/busybox');sh=r/'bin/sh'
if not sh.is_symlink():sh.symlink_to('busybox')
deps={};order=[]
for line in (m/'modules.dep').read_text().splitlines():
 key,values=line.split(':');deps[Path(key).name]=[Path(x).name for x in values.split()]
def add(name):
 if name in order:return
 for child in deps[name]:add(child)
 order.append(name);shutil.copy(m/name,r/'lib/modules'/name)
for name in (m/'modules.load').read_text().split():add(name)
(r/'load.order').write_text('\n'.join(order)+'\n')
files=sorted(str(f.relative_to(r)) for f in r.rglob('*'))
raw=subprocess.run(['cpio','--quiet','-o','-H','newc','--reproducible','--owner=0:0'],cwd=r,input=('\n'.join(files)+'\n').encode(),stdout=subprocess.PIPE,check=True).stdout
out=Path('out/base-only.cpio.gz');out.write_bytes(gzip.compress(raw,mtime=0))
listing=subprocess.run(['cpio','--quiet','-it'],input=gzip.decompress(out.read_bytes()),stdout=subprocess.PIPE,check=True).stdout.decode().splitlines()
assert listing==files
print(len(order),'modules',len(files),'entries',out.stat().st_size,'bytes')
