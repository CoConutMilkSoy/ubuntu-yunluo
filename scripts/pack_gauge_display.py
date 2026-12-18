from pathlib import Path as P
import hashlib,shutil,subprocess as sp,os
os.chdir(P(__file__).resolve().parents[1])
old=P('out/resolute-gpu-full-init');r=P('out/resolute-gauge-display-init')
base=P('out/resolute-gauge-capacity.img');assert hashlib.sha256(base.read_bytes()).hexdigest()=='32dda02bef25675a593b911c0e893bc0deefc004df2098b6f6e810586ce48fc5'
import ctypes as C,struct,gzip
mod=P('yun/mod/mt6358_battery.ko')
candidate=P(P('build/verify-lfs/stage.path').read_text().strip())/'initramfs'/mod
assert hashlib.sha256(candidate.read_bytes()).hexdigest()=='c0e48526a31adccd01f3ad8dfc6335c8c8d64d60ba1bb9df381cebce9dc0cc60'
shutil.copytree(old,r,symlinks=True)
shutil.copyfile(candidate,r/mod)
src=base.read_bytes()
paths=sorted(str(p.relative_to(r)) for p in r.rglob('*'));raw=sp.run(['cpio','--quiet','-o','-H','newc','--reproducible','--owner=0:0'],cwd=r,input=('\n'.join(paths)+'\n').encode(),stdout=sp.PIPE,check=True).stdout
k=P('out/resolute-vt/arch/arm64/boot/Image.gz').read_bytes();h=bytearray(src[:4096]);assert h[:8]==b'ANDROID!' and struct.unpack_from('<I',h,40)[0]==4 and struct.unpack_from('<I',h,1580)[0]==0
lib=C.CDLL('liblz4.so.1');size=8<<20;tmp=C.create_string_buffer(lib.LZ4_compressBound(size));ram=bytearray(bytes.fromhex('02214c18'))
for i in range(0,len(raw),size):
 x=raw[i:i+size];s=lib.LZ4_compress_default(x,tmp,len(x),len(tmp));assert s>0;ram+=struct.pack('<I',s)+tmp.raw[:s]
struct.pack_into('<II',h,8,len(k),len(ram));img=h+k+bytes(-len(k)%4096)+ram+bytes(-len(ram)%4096);assert len(img)<67108864
P('out/resolute-gauge-display.img').write_bytes(img);print(len(img),'bytes')
