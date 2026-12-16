import ctypes as C,os,subprocess as sp,struct,gzip,hashlib,shutil
from pathlib import Path as P
os.chdir(P(__file__).resolve().parents[1]);r=P('out/resolute-gauge-init');old=P('out/resolute-init');mod='yun/mod/mt6358_battery.ko'
if not r.exists():shutil.copytree(old,r,symlinks=True)
shutil.copyfile('out/resolute-gauge-build/candidate.ko',r/mod)
assert [f.relative_to(old).as_posix() for f in old.rglob('*') if f.is_file() and f.read_bytes()!=(r/f.relative_to(old)).read_bytes()]==[mod]
src=P('out/noble-persistent-vt.img').read_bytes();assert hashlib.sha256(src).hexdigest()=='f52e3b6a1179595122183f4e7fab18b250e0e9234926c4f4ad02b1c0829f7d13'
paths=sorted(str(p.relative_to(r)) for p in r.rglob('*'));raw=sp.run(['cpio','--quiet','-o','-H','newc','--reproducible','--owner=0:0'],cwd=r,input=('\n'.join(paths)+'\n').encode(),stdout=sp.PIPE,check=True).stdout
k=P('out/resolute-vt/arch/arm64/boot/Image.gz').read_bytes();h=bytearray(src[:4096]);assert h[:8]==b'ANDROID!' and struct.unpack_from('<I',h,40)[0]==4 and struct.unpack_from('<I',h,1580)[0]==0
lib=C.CDLL('liblz4.so.1');size=8<<20;tmp=C.create_string_buffer(lib.LZ4_compressBound(size));ram=bytearray(bytes.fromhex('02214c18'))
for i in range(0,len(raw),size):
 x=raw[i:i+size];s=lib.LZ4_compress_default(x,tmp,len(x),len(tmp));assert s>0;ram+=struct.pack('<I',s)+tmp.raw[:s]
struct.pack_into('<II',h,8,len(k),len(ram));img=h+k+bytes(-len(k)%4096)+ram+bytes(-len(ram)%4096);assert len(img)<67108864
P('out/resolute-gauge.img').write_bytes(img);print(len(img),'bytes')
