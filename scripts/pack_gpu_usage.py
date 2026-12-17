from pathlib import Path as P
import hashlib,shutil,subprocess as sp,os
os.chdir(P(__file__).resolve().parents[1])
old=P('out/resolute-gauge-init');r=P('out/resolute-gpu-usage-init')
base=P('out/resolute-gauge.img');assert hashlib.sha256(base.read_bytes()).hexdigest()=='67435a628287cf4c4959dfbb154582f3b20718752547e639b615c8eeb6ab53e7'
gpu=P('bundle/usr/local/lib/yunluo/gpu');mod=gpu/'modules/panfrost.ko';sha=gpu/'SHA256SUMS'
import ctypes as C,struct,gzip
candidate=P(P('build/verify-lfs/stage.path').read_text().strip())/'initramfs'/mod
h=hashlib.sha256(candidate.read_bytes()).hexdigest();assert h=='aeeb34537b0c74534f05da0dca04441bf2cec99000ff191b85c1038cd5865a1e'
shutil.copytree(old,r,symlinks=True)
shutil.copyfile(candidate,r/mod)
prev=hashlib.sha256((old/mod).read_bytes()).hexdigest();txt=(r/sha).read_text();assert txt.count(prev+'  modules/panfrost.ko')==1
(r/sha).write_text(txt.replace(prev+'  modules/panfrost.ko',h+'  modules/panfrost.ko'))
sp.run(['sha256sum','--quiet','-c','SHA256SUMS'],cwd=r/gpu,check=True)
sp.run(['tar','--owner=0','--group=0','-czf','out/resolute-gpu-usage-modules.tar.gz','-C',r/'bundle','.'],check=True)
src=base.read_bytes()
paths=sorted(str(p.relative_to(r)) for p in r.rglob('*'));raw=sp.run(['cpio','--quiet','-o','-H','newc','--reproducible','--owner=0:0'],cwd=r,input=('\n'.join(paths)+'\n').encode(),stdout=sp.PIPE,check=True).stdout
k=P('out/resolute-vt/arch/arm64/boot/Image.gz').read_bytes();h=bytearray(src[:4096]);assert h[:8]==b'ANDROID!' and struct.unpack_from('<I',h,40)[0]==4 and struct.unpack_from('<I',h,1580)[0]==0
lib=C.CDLL('liblz4.so.1');size=8<<20;tmp=C.create_string_buffer(lib.LZ4_compressBound(size));ram=bytearray(bytes.fromhex('02214c18'))
for i in range(0,len(raw),size):
 x=raw[i:i+size];s=lib.LZ4_compress_default(x,tmp,len(x),len(tmp));assert s>0;ram+=struct.pack('<I',s)+tmp.raw[:s]
struct.pack_into('<II',h,8,len(k),len(ram));img=h+k+bytes(-len(k)%4096)+ram+bytes(-len(ram)%4096);assert len(img)<67108864
P('out/resolute-gpu-usage.img').write_bytes(img);print(len(img),'bytes')
