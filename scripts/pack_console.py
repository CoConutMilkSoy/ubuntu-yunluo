from pathlib import Path as P
import gzip,struct,subprocess as sp,shutil,os
os.chdir(P(__file__).resolve().parents[1]); r=P('out/console-root');y=r/'yun';y.mkdir(parents=True,exist_ok=True)
for d in ['config','proc','dev','sys','tmp']:(r/d).mkdir(exist_ok=True)
for f in ['init-console','bin/battery']:
 p=r/'init' if f=='init-console' else y/'battery';p.write_text((P('initramfs')/f).read_text().replace('/bin','/yun').replace('/lib/modules/','/yun/mod/'));p.chmod(0o755)
shutil.copy('initramfs/bin/busybox',y/'busybox');shutil.copy('initramfs/load.order',r/'load.order');shutil.copytree('initramfs/lib/modules',y/'mod',dirs_exist_ok=True)
if not (y/'sh').is_symlink():(y/'sh').symlink_to('busybox')
for p in [r/'init',y/'battery']:sp.run(['qemu-aarch64',y/'busybox','sh','-n',p],check=True)
paths=sorted(str(p.relative_to(r)) for p in r.rglob('*'))
raw=sp.run(['cpio','--quiet','-o','-H','newc','--reproducible','--owner=0:0'],cwd=r,input=('\n'.join(paths)+'\n').encode(),stdout=sp.PIPE,check=True).stdout
ram=gzip.compress(raw,compresslevel=3,mtime=0);src=P('extracted/boot');h=bytearray((src/'header').read_bytes());k=(src/'kernel.gz').read_bytes();assert struct.unpack_from('<I',h,8)[0]==len(k) and h[:8]==b'ANDROID!';struct.pack_into('<I',h,12,len(ram));struct.pack_into('<I',h,1580,0)
def pad(x):return x+bytes(-len(x)%4096)
out=P('out/console-gki.img');out.write_bytes(h+pad(k)+pad(ram));img=out.read_bytes();off=4096+len(pad(k));assert gzip.decompress(img[off:off+struct.unpack_from('<I',img,12)[0]])==raw and len(img)<67108864
print(out,len(img));print((r/'init').read_text()[:320])
