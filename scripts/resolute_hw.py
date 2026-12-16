from pathlib import Path as P
import hashlib,shutil,subprocess,tarfile
r=P('out/resolute-hw/payload');r.mkdir(parents=True,exist_ok=False)
k=P('out/noble-vt/include/config/kernel.release').read_text().strip();assert k=='5.10.243-android12-9-gd92da041e3ad'
def put(n,src=None,text=None,mode=0o644):
 p=r/n;p.parent.mkdir(parents=True,exist_ok=True);assert not p.exists()
 if src:p.write_bytes(P(src).read_bytes())
 else:p.write_text(text)
 p.chmod(mode)
u='etc/systemd/system/';d='usr/local/lib/yunluo/';m='usr/lib/modules/'+k+'/'
for src,name in [('out/persist-gpu','gpu'),('out/radio-persist','radio')]:
 a=P(src);subprocess.run(['sha256sum','-c','--quiet','SHA256SUMS'],cwd=a,check=True)
 for n in [x.split('  ')[1] for x in (a/'SHA256SUMS').read_text().splitlines()]+['SHA256SUMS']:
  put(d+name+'/'+n,a/n,mode=0o755 if n in ['load-gpu','console-launch','init.sh','wait.sh'] else 0o644)
 for f in a.glob('yunluo-*.service'):
  if f.name!='yunluo-wpa.service':put(u+f.name,f)
for f in P('out/radio-persist/firmware').glob('*'):
 for pre in ['vendor/firmware/','usr/lib/firmware/']:put(pre+f.name,f)
for f in P('out/panel-test').glob('*.bin'):put('usr/lib/firmware/'+f.name,f)
for f in [P('out/yun_backlight.ko'),*P('out/panel-test').glob('*.ko')]:put(m+'extra/'+f.name,f)
for n in ['modules.builtin','modules.builtin.modinfo']:put(m+n,'out/noble-vt/'+n)
put(m+'modules.order',text='extra/xiaomi_touch.ko\nextra/nt36523_touch.ko\nextra/yun_backlight.ko\n')
put(d+'touch-init.sh','display/gdm/touch-init.sh',mode=0o755);put(d+'backlight-restore.py','display/wayland/backlight-restore.py')
put(u+'yunluo-touch.service','display/gdm/yunluo-touch.service');put(u+'yunluo-backlight.service','display/wayland/yunluo-backlight.service');put(u+'gdm.service.d/yunluo.conf','display/gdm/yunluo.conf');put(u+'yunluo-bt.service.d/display.conf','display/gdm/display.conf')
put('etc/modules-load.d/yunluo-backlight.conf',text='yun_backlight\n')
put('etc/udev/rules.d/99-yunluo-touch.rules',text='SUBSYSTEM=="input", KERNEL=="event*", ATTRS{name}=="NVTCapacitiveTouchScreen", ENV{LIBINPUT_CALIBRATION_MATRIX}="-1 0 1 0 -1 1"\n')
put('etc/udev/rules.d/99-yunluo-rfkill.rules',text='SUBSYSTEM=="misc", KERNEL=="rfkill", GROUP="yunluo", MODE="0660"\n')
put('etc/NetworkManager/conf.d/90-yunluo-wifi.conf',text='[keyfile]\nunmanaged-devices=interface-name:ap0;interface-name:wlan1;interface-name:p2p0\n')
put(u+'upower.service.d/yunluo.conf',text='[Service]\nPrivateUsers=no\n')
files=sorted(p for p in r.rglob('*') if p.is_file());put('SHA256SUMS',text=''.join(hashlib.sha256(p.read_bytes()).hexdigest()+'  '+str(p.relative_to(r))+'\n' for p in files))
with tarfile.open('out/yun-hw.tar','w') as t:
 for p in files+[r/'SHA256SUMS']:
  i=t.gettarinfo(str(p),str(p.relative_to(r)));i.uid=i.gid=0;i.uname=i.gname='root'
  with p.open('rb') as f:t.addfile(i,f)
print(len(files),'files',k)
