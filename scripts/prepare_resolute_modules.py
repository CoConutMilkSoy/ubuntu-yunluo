from pathlib import Path as P
import collections,os,subprocess as sp,hashlib,shutil
os.chdir(P(__file__).resolve().parents[1]); r=P('out/resolute-init');b=P('out/resolute-vt');k=(b/'include/config/kernel.release').read_text().strip();assert k=='5.10.243-android12-9-gd92da041e3ad'
idx=collections.defaultdict(list);norm=lambda p:p.stem.replace('-','_')
for d in [b,P('out/resolute-extra')]:
 for f in d.rglob('*.ko'):idx[norm(f)].append(f)
assert not r.exists();shutil.copytree('out/persistent-root',r,symlinks=True);src=P('out/resolute-hw/payload');payload=r/'bundle';base=P('usr/local/lib/yunluo');ext=P('usr/lib/modules')/k/'extra'
for sub in [base/'gpu',base/'radio',ext]:shutil.copytree(src/sub,payload/sub)
allmods=list(r.rglob('*.ko'));assert len(allmods)==187 and len({norm(m) for m in allmods})==187
for m in allmods:
 f,=idx[norm(m)];sp.run(['toolchains/clang-r416183b/bin/llvm-strip','--strip-debug',str(f),'-o',str(m)],check=True);m.chmod(0o644)
for n in ['gpu','radio']:
 d=payload/base/n;p=d/'SHA256SUMS'; names=[l.split('  ',1)[1] for l in p.read_text().splitlines()];p.write_text(''.join(hashlib.sha256((d/v).read_bytes()).hexdigest()+'  '+v+'\n' for v in names));sp.run(['sha256sum','--quiet','-c','SHA256SUMS'],cwd=d,check=True)
for d in [payload,*payload.rglob('*')]:
 if d.is_dir():d.chmod(0o755)
 elif d.stat().st_mode & 0o111:d.chmod(0o755)
 else:d.chmod(0o644)
sp.run(['tar','--owner=0','--group=0','-czf',str(P('out/resolute-modules.tar.gz').resolve()),'-C',str(payload),'.'],check=True)
(r/'stage').mkdir();a=(r/'init').read_text();assert a.count('mdev -s\n')==1 and a.count(' for fs in config')==1
a=a.replace('mdev -s\n','mdev -s\nfor node in null zero random urandom; do [ ! -c /dev/$node ] || chmod 0666 /dev/$node; done\n')
block=''' # RAM-only, leaves the old kernel's matching on-disk drivers untouched.
 if /yun/mount -t tmpfs -o size=96m,mode=0755 tmpfs /stage && /yun/cp -a /bundle/. /stage/; then
  for sub in usr/local/lib/yunluo/gpu usr/local/lib/yunluo/radio usr/lib/modules/RELEASE/extra; do
   /yun/mount -o bind /stage/$sub /newroot/$sub || echo "yunluo: failed to bind $sub" >/dev/kmsg
  done
  /yun/umount /stage
 else
  echo 'yunluo: RAM module staging failed' >/dev/kmsg
 fi
'''.replace('RELEASE',k)
a=a.replace(' for fs in config',block+' for fs in config');(r/'init').write_text(a);sp.run(['qemu-aarch64',r/'yun/busybox','sh','-n',r/'init'],check=True);print(len(allmods),'modules, payload bytes',sum(f.stat().st_size for f in payload.rglob('*') if f.is_file()))
