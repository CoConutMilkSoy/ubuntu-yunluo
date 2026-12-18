import ctypes as C,os,subprocess as sp,struct,gzip,hashlib,zlib,tarfile
from pathlib import Path as P
os.chdir(P(__file__).resolve().parents[1]);r=P('out/resolute-gauge-capacity-init');b=P('out/resolute-vt');img=P('out/resolute-gauge-capacity.img').read_bytes();ks,rs=struct.unpack_from('<II',img,8);i=4096+ks+(-ks)%4096;assert len(img)==i+rs+(-rs)%4096 and len(img)<67108864
v=gzip.decompress(img[4096:4096+ks]);assert v==(b/'arch/arm64/boot/Image').read_bytes() and b'yunluo@resolute-lab' in v
cfg=zlib.decompress(v[v.index(b'IKCFG_ST\x1f\x8b')+8:],31);assert all(('CONFIG_'+x+'=y').encode() in cfg.splitlines() for x in 'USER_NS PID_NS IPC_NS SYSVIPC TMPFS_XATTR TMPFS_POSIX_ACL CGROUP_PIDS MODVERSIONS VT'.split())
lib=C.CDLL('liblz4.so.1');sz=8<<20;tmp=C.create_string_buffer(sz);end=i+rs;assert img[i:i+4]==bytes.fromhex('02214c18');i+=4;raw=bytearray()
while i<end:
 n=struct.unpack_from('<I',img,i)[0];i+=4;assert i+n<=end;z=lib.LZ4_decompress_safe(bytes(img[i:i+n]),tmp,n,sz);assert z>0;raw+=tmp.raw[:z];i+=n
paths=sorted(str(p.relative_to(r)) for p in r.rglob('*'));assert raw==sp.run(['cpio','--quiet','-o','-H','newc','--reproducible','--owner=0:0'],cwd=r,input=('\n'.join(paths)+'\n').encode(),stdout=sp.PIPE,check=True).stdout
with tarfile.open('out/resolute-gpu-full-modules.tar.gz') as t:
 for f in t:
  if f.isfile():assert t.extractfile(f).read()==(r/'bundle'/f.name).read_bytes()
s={l.split()[1]:int(l.split()[0],16) for l in (b/'vmlinux.symvers').read_text().splitlines()};mods={m.stem.replace('-','_'):m for m in r.rglob('*.ko')};assert len(mods)==187
refs=[];seen=set();order=(r/'load.order').read_text().splitlines()+(r/'bundle/usr/local/lib/yunluo/gpu/load.order').read_text().splitlines()+[n+'.ko' for n in 'btif_drv connadp wmt_drv wmt_chrdev_wifi wlan_drv_gen4m_6789 bt_drv_connac1x xiaomi_touch nt36523_touch yun_backlight'.split()]
for f in order:
 name=P(f).stem.replace('-','_');m=str(mods[name].resolve());deps=set(sp.check_output(['modinfo','-F','depends',m],text=True).strip().replace('-','_').split(','))-{''};assert deps<=seen,(name,deps-seen);seen.add(name)
 for opt in ['--show-exports','--show-modversions']:
  p=sp.run(['modprobe',opt,m],capture_output=True,text=True)
  if opt=='--show-modversions':p.check_returncode();assert p.stdout.strip()
  for l in p.stdout.splitlines():
   c,n=l.split()
   if opt=='--show-exports':s.setdefault(n,int(c,16))
   else:refs.append((name,n,int(c,16)))
bad=[(m,n) for m,n,c in refs if s.get(n)!=c];assert not bad and len(refs)==9245 and len(seen)==187,bad[:3];report=f'187 modules, {len(refs)} refs, 0 mismatches, dependency order OK, kernel and initramfs verified, boot bytes {len(img)}';print(report);P('out/resolute-gauge-capacity-abi-report.txt').write_text(report+'\n');P('out/resolute-gauge-capacity-manifest.sha256').write_text(''.join(hashlib.sha256(P(f).read_bytes()).hexdigest()+'  '+f+'\n' for f in ['out/resolute-gauge-capacity.img','out/resolute-gpu-full.img','out/resolute-gpu-full-modules.tar.gz','out/resolute-gauge-capacity-abi-report.txt']))

old=P('out/resolute-gpu-full.img').read_bytes();assert hashlib.sha256(old).hexdigest()=='c3d0a1a1ad1033eb666e157285fb7df35f711eabd53b5812a074a0f85c22ca46'
assert old[:12]==img[:12] and old[16:4096+ks]==img[16:4096+ks]
def unpack(data):
 k,n=struct.unpack_from('<II',data,8);pos=4096+k+(-k)%4096;end=pos+n;pos+=4;out=bytearray()
 while pos<end:
  size=struct.unpack_from('<I',data,pos)[0];pos+=4;z=lib.LZ4_decompress_safe(data[pos:pos+size],tmp,size,sz);assert z>0;out+=tmp.raw[:z];pos+=size
 files={};pos=0
 while True:
  assert out[pos:pos+6]==b'070701';fields=[int(out[pos+6+j*8:pos+14+j*8],16) for j in range(13)];pos+=110;name=out[pos:pos+fields[11]-1].decode();pos=(pos+fields[11]+3)&~3
  if name=='TRAILER!!!':break
  files[name]=(fields[1:4],hashlib.sha256(out[pos:pos+fields[6]]).hexdigest());pos=(pos+fields[6]+3)&~3
 return files
a,c=unpack(old),unpack(img);assert a.keys()==c.keys();diff=[n for n in a if a[n]!=c[n]];print('changed entries',diff);assert diff==['yun/mod/mt6358_battery.ko']
assert c[diff[0]][1]=='15a5b5cad04b769f8822389378c91736a69d6b768fc230ec66e2d7c724457285'
