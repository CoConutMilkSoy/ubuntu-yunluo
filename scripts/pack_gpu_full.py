from pathlib import Path as P
import hashlib,shutil,subprocess as sp,os
os.chdir(P(__file__).resolve().parents[1])
old=P('out/resolute-gpu-usage-init');r=P('out/resolute-gpu-full-init')
base=P('out/resolute-gpu-usage.img');assert hashlib.sha256(base.read_bytes()).hexdigest()=='73da28c393876aec98b4d9a792ba9847db5829832d33d10af0cfa1a20ab0ca58'
gpu=P('bundle/usr/local/lib/yunluo/gpu');mod=gpu/'modules/panfrost.ko';sha=gpu/'SHA256SUMS'
import ctypes as C,struct,gzip
candidate=P(P('build/verify-lfs/stage.path').read_text().strip())/'initramfs'/mod
h=hashlib.sha256(candidate.read_bytes()).hexdigest();assert h=='e1c74e21d12f9ff507901bf2182654e2e59882b162d3b7f4601686e2c1b9e94c'
shutil.copytree(old,r,symlinks=True)
shutil.copyfile(candidate,r/mod)
prev=hashlib.sha256((old/mod).read_bytes()).hexdigest();txt=(r/sha).read_text();assert txt.count(prev+'  modules/panfrost.ko')==1
(r/sha).write_text(txt.replace(prev+'  modules/panfrost.ko',h+'  modules/panfrost.ko'))
sp.run(['sha256sum','--quiet','-c','SHA256SUMS'],cwd=r/gpu,check=True)
sp.run(['tar','--owner=0','--group=0','-czf','out/resolute-gpu-full-modules.tar.gz','-C',r/'bundle','.'],check=True)
src=base.read_bytes()
paths=sorted(str(p.relative_to(r)) for p in r.rglob('*'));raw=sp.run(['cpio','--quiet','-o','-H','newc','--reproducible','--owner=0:0'],cwd=r,input=('\n'.join(paths)+'\n').encode(),stdout=sp.PIPE,check=True).stdout
k=P('out/resolute-vt/arch/arm64/boot/Image.gz').read_bytes();h=bytearray(src[:4096]);assert h[:8]==b'ANDROID!' and struct.unpack_from('<I',h,40)[0]==4 and struct.unpack_from('<I',h,1580)[0]==0
lib=C.CDLL('liblz4.so.1');size=8<<20;tmp=C.create_string_buffer(lib.LZ4_compressBound(size));ram=bytearray(bytes.fromhex('02214c18'))
for i in range(0,len(raw),size):
 x=raw[i:i+size];s=lib.LZ4_compress_default(x,tmp,len(x),len(tmp));assert s>0;ram+=struct.pack('<I',s)+tmp.raw[:s]
struct.pack_into('<II',h,8,len(k),len(ram));img=h+k+bytes(-len(k)%4096)+ram+bytes(-len(ram)%4096);assert len(img)<67108864
P('out/resolute-gpu-full.img').write_bytes(img);print(len(img),'bytes')
