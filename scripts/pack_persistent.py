import ctypes as C
import os,subprocess as sp,shutil,struct,gzip,hashlib,uuid
from pathlib import Path as P
os.chdir(P(__file__).resolve().parents[1]);r=P('out/persistent-root');shutil.copytree('out/noble-root',r,dirs_exist_ok=True,symlinks=True)
u=P('configs/rootfs.uuid')
if not u.exists():u.write_text(str(uuid.uuid4())+'\n')
uuidhex=uuid.UUID(u.read_text().strip()).hex
init=P('out/noble-root/init').read_text().split('until [ -d /sys/class/udc/')[0]
setup=P('out/noble-root/init').read_text().split('setup() {',1)[1].split('\nsetup\n',1)[0]
init+='setup() {'+setup+'''
setup || echo USB-not-ready >/dev/kmsg
rootdev=
for attempt in $(seq 1 30); do
 for d in /sys/class/block/*; do
  grep -qx 'PARTNAME=userdata' "$d/uevent" || continue
  [ "$(cat "$d/size")" = 226951104 ] || continue
  dev=/dev/${d##*/}
  [ -b "$dev" ] || continue
  id=$(dd if="$dev" bs=1 skip=1128 count=16 2>/dev/null | od -An -tx1 | tr -d '[:space:]')
  [ "$id" = EXPECTED ] || continue
  rootdev=$dev
  break
 done
 [ -n "$rootdev" ] && break
 sleep 1
done
if [ -n "$rootdev" ] && mount -t ext4 -o rw,noatime "$rootdev" /newroot && [ -x /newroot/usr/lib/systemd/systemd ] && [ -f /newroot/etc/yunluo-installed ]; then
 cd /
 export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:/yun
 for fs in config sys dev proc; do
  if grep -q " /$fs " /proc/mounts; then /yun/mount -o move /$fs /newroot/$fs || { echo mount-move-failed >/dev/kmsg; while :; do sleep 30; done; }; fi
 done
 exec /yun/switch_root /newroot /sbin/init
fi
echo 'Ubuntu root missing or invalid; no format attempted' >/dev/kmsg
while :; do sleep 30; done
'''.replace('EXPECTED',uuidhex)
(r/'init').write_text(init);sp.run(['qemu-aarch64',r/'yun/busybox','sh','-n',r/'init'],check=True)
exec('paths=sorted'+P('scripts/pack_noble.py').read_text().split('paths=sorted',1)[1].replace('out/noble-ram.img','out/noble-persistent.img'))
