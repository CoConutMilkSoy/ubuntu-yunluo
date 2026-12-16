import ctypes as C
import os,subprocess as sp,shutil,struct,gzip,hashlib
from pathlib import Path as P
os.chdir(P(__file__).resolve().parents[1]);r=P('out/noble-root');shutil.copytree('out/guard-root',r,dirs_exist_ok=True,symlinks=True)
init=(P('out/guard-root/init')).read_text().replace('mount -t tmpfs tmpfs /dev','mount -t devtmpfs devtmpfs /dev || mount -t tmpfs tmpfs /dev');init=init.replace(' sleep 2\ndone',''' if [ -f /tmp/noble-ready ] && [ -x /newroot/usr/lib/systemd/systemd ] && grep -q ' /newroot tmpfs ' /proc/mounts; then
  cd /
  export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:/yun
  for fs in config sys dev proc; do /yun/mount -o move /$fs /newroot/$fs || echo move-failed-$fs; done
  exec /yun/switch_root /newroot /sbin/init
 fi
 sleep 2
done''');assert '/yun/switch_root' in init;(r/'init').write_text(init);(r/'newroot').mkdir(exist_ok=True);sp.run(['qemu-aarch64',r/'yun/busybox','sh','-n',r/'init'],check=True)
paths=sorted(str(p.relative_to(r)) for p in r.rglob('*'));raw=sp.run(['cpio','--quiet','-o','-H','newc','--reproducible','--owner=0:0'],cwd=r,input=('\n'.join(paths)+'\n').encode(),stdout=sp.PIPE,check=True).stdout
kdata=P('out/noble-min/arch/arm64/boot/Image.gz').read_bytes();assert b'yunluo@noble-lab' in gzip.decompress(kdata);h=bytearray(P('extracted/boot/header').read_bytes());struct.pack_into('<I',h,8,len(kdata));struct.pack_into('<I',h,1580,0);img=bytes(h)+kdata+bytes(-len(kdata)%4096);pos=len(img)
s=P('scripts/pack_vic_lz4.py').read_text();exec('magic='+s.split(';magic=',1)[1].replace('out/console-vic-lz4.img','out/noble-ram.img'))
