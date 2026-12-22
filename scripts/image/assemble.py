"""Assemble only the modules referenced by the device boot and service lists."""
import ctypes as C
import gzip, hashlib, os, shutil, struct, subprocess as sp, sys, tempfile, uuid
from pathlib import Path as P

if not __debug__:
    raise SystemExit('Python assertions required')
out = P(os.environ['OUT'])
b = out/'kernel'
images = out/'images'
k = (b/'include/config/kernel.release').read_text().strip()
run = lambda *args, **kw: sp.run(args, check=True, **kw)
# The minimal archive and local DEB pool are maintainer inputs only.
ledger = P('runtime/SHA256SUMS').read_text().splitlines()
checks = [l for l in ledger if not l.split('  ',1)[1].startswith(('packages/', 'ubuntu/'))]
inputs = {path: digest for digest, path in (line.split('  ', 1) for line in checks)}
if len(inputs) < 15 or 'firmware/sipa.bin' not in inputs:
    sys.exit('Incomplete board firmware manifest in runtime/SHA256SUMS')
run('sha256sum','--quiet','-c','-',cwd='runtime',input='\n'.join(checks)+'\n',text=True)
work = P(tempfile.mkdtemp(dir=out, prefix='stage.'))
r = work/'initramfs'
root = work/'overlay'
shutil.copytree('packaging/rootfs', root)
for sub in ['config','sys','proc','dev','tmp','newroot','yun/mod']:
    (r/sub).mkdir(parents=True, exist_ok=True)
uid = uuid.UUID(os.environ['ROOT_UUID']) if 'ROOT_UUID' in os.environ else uuid.uuid4()
init = P('packaging/resolute/init.in').read_text()
assert init.count('@ROOT_UUID_HEX@') == 1
if k != os.environ['KERNEL_RELEASE']:
    sys.exit('Kernel release changed; run ./build.sh drivers first')
(r/'init').write_text(init.replace('@ROOT_UUID_HEX@', uid.hex))
(r/'init').chmod(0o755)
for name in ['busybox','sh','battery']:
    dst = r/'yun'/name
    shutil.copyfile('initramfs/bin/battery' if name=='battery' else 'runtime/busybox',dst)
    dst.chmod(0o755)
shutil.copyfile('packaging/resolute/load.order', r/'load.order')
base = P('usr/local/lib/yunluo')
modules = root/'usr/lib/modules'/k
gpu,radio = (root/base/n for n in ['gpu','radio'])
for d in [gpu,radio]:shutil.copytree(P('packaging')/d.name,d)
for f in [gpu/'load-gpu',radio/'init.sh',radio/'wait.sh']: f.chmod(0o755)
# Only install checksummed files. The tablet uses the vendor firmware path
# for the amplifier, the Linux path for touch, and both paths for radio.
firmware = {}
for path, digest in inputs.items():
    if not path.startswith('firmware/'):
        continue
    name = P(path).name
    if name == 'sipa.bin':
        directories = ['vendor/firmware']
    elif name.startswith('novatek_'):
        directories = ['usr/lib/firmware']
    else:
        directories = ['usr/lib/firmware', 'vendor/firmware']
    for directory in directories:
        dest = P(directory)/name
        (root/directory).mkdir(parents=True, exist_ok=True)
        shutil.copyfile(P('runtime')/path, root/dest)
        firmware[dest] = digest

def key(f):return P(f).stem.replace('-','_')
index={}
for f in b.rglob('*.ko'):index.setdefault(key(f),[]).append(f)
for f in (out/'drivers.list').read_text().splitlines():index[key(f)]=[P(f)]
sym={l.split()[1]:int(l.split()[0],16) for l in (b/'vmlinux.symvers').read_text().splitlines()}
seen=set(); refs=[]
early = (r/'load.order').read_text().splitlines()
platform = [name+'.ko' for name in (root/'etc/modules-load.d/00-yunluo-platform.conf').read_text().splitlines()]
radio_names = 'cfg80211 mac80211 btif_drv connadp wmt_drv wmt_chrdev_wifi wlan_drv_gen4m_6789 bt_drv_connac1x'
ordered = (gpu/'load.order').read_text().splitlines() + [n+'.ko' for n in radio_names.split()]
ordered += ['xiaomi_touch.ko', 'nt36523_touch.ko', 'yun_otg.ko']
otg = P('drivers/yun_otg')
audio = root/base/'audio'
shutil.copytree('packaging/audio', audio)
(audio/'load-audio').chmod(0o755)
shutil.copyfile('packaging/resolute/audio.load.order', audio/'load.order')
packaged = {key(n) for n in early + platform + ordered + ['yun_backlight.ko']}
audio_only = [n for n in (audio/'load.order').read_text().splitlines() if key(n) not in packaged]
ordered += audio_only
motion = ['hf_manager.ko', 'sensorhub.ko', 'yun_motion.ko']
ordered += motion
for name in ['snd_soc_mt6366', 'yun_motion']:
    if len(index.get(name, [])) != 1 or index[name][0].is_relative_to(b):
        sys.exit('Missing board audio or motion module; run ./build.sh drivers first')
camera = root/base/'camera'
shutil.copytree('packaging/camera', camera)
shutil.copyfile('drivers/yun_camera/worker.py', camera/'worker.py')
(camera/'load-camera').chmod(0o755)
camera_modules = (camera/'load.order').read_text().splitlines()
for name in ['camera_dip_isp6s', 'mainaf', 'yun_camera']:
    if len(index.get(name, [])) != 1 or index[name][0].is_relative_to(b):
        sys.exit('Missing patched camera drivers; run ./build.sh drivers first')
ordered += camera_modules
# Only the board services know the required panel, WMT and audio probe order.
# Suppress alias-based udev loading while retaining explicit modprobe requests.
policy = root/'etc/modprobe.d/yunluo.conf'
policy.parent.mkdir(parents=True, exist_ok=True)
policy.write_text(''.join(f'blacklist {key(n)}\n' for n in ordered))
paths = []
for n in early + platform + ['yun_backlight.ko'] + ordered:
    src, = index[key(n)]
    rel = P('kernel')/src.relative_to(b) if src.is_relative_to(b) else P('extra')/n
    paths.append(str(rel))
    m = modules/rel
    m.parent.mkdir(parents=True, exist_ok=True)
    run('llvm-strip','--strip-debug',src,'-o',m)
    def info(field):return sp.check_output(['modinfo','-F',field,m],text=True).strip()
    if n == 'nt36523_touch.ko' and 'boot_fw_ready:bool' not in info('parmtype').splitlines():
        sys.exit('Missing NT36523 startup patch; run ./build.sh drivers first')
    assert info('vermagic').split()[0]==k and key(n) not in seen,n
    deps=set(info('depends').replace('-','_').split(','))-{''}
    assert deps<=seen,(n,deps-seen)
    seen.add(key(n))
    for opt in ['--show-exports','--show-modversions']:
        res=sp.run(['modprobe',opt,m],capture_output=True,text=True)
        if opt=='--show-modversions':res.check_returncode();assert res.stdout.strip()
        for line in res.stdout.splitlines():
            c,name=line.split()
            if opt=='--show-exports':sym.setdefault(name,int(c,16))
            else:refs.append((n,name,int(c,16)))
    if n in early:
        shutil.copyfile(m, r/'yun/mod'/n)
bad=[(n,name) for n,name,c in refs if sym.get(name)!=c]
assert not bad and len(seen)==188+len(audio_only)+len(camera_modules)+len(motion),(len(seen),bad[:5])
print('ABI OK:',len(seen),'modules,',len(refs),'refs',flush=True)
def manifest(d,files):
    with (d/'SHA256SUMS').open('w') as dst:
        for f in sorted(files):
            with f.open('rb') as fd:h=hashlib.file_digest(fd,'sha256').hexdigest()
            dst.write(f'{h}  {f.relative_to(d)}\n')
for d in [gpu,radio,audio,camera]:manifest(d,[f for f in d.rglob('*') if f.is_file()])
for n in ['modules.builtin','modules.builtin.modinfo']:
    shutil.copyfile(b/n, modules/n)
(modules/'modules.order').write_text(''.join(path+'\n' for path in paths))
units=root/'etc/systemd/system';units.mkdir(parents=True,exist_ok=True)
for name, directory, mode in [
    ('yun-otg', root/'usr/local/sbin', 0o755),
    ('yun-otg-auto', root/base, 0o755),
    ('yun-otg.service', units, 0o644),
    ('yun-otg-auto.service', units, 0o644),
    ('yun-otg.desktop', root/'usr/local/share/applications', 0o644),
]:
    directory.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(otg/name, directory/name)
    (directory/name).chmod(mode)
for d in [gpu,radio,audio,camera,P('display/gdm'),P('display/wayland')]:
    for f in d.glob('yunluo-*.service'):shutil.copyfile(f,units/f.name)
for src,dest in [('display/gdm/yunluo.conf','gdm.service.d/yunluo.conf'),('display/gdm/display.conf','yunluo-bt.service.d/display.conf')]:
    (units/dest).parent.mkdir(exist_ok=True);shutil.copyfile(src,units/dest)
for src in ['display/gdm/touch-init.sh','display/wayland/backlight-restore.py']:
    dest=root/base/P(src).name;shutil.copyfile(src,dest);dest.chmod(0o755)
d=root/'etc/systemd/user/org.gnome.Shell@.service.d';d.mkdir(parents=True);shutil.copyfile('packaging/resolute/90-yunluo-cursor.conf',d/'90-yunluo-cursor.conf')
if sys.argv[1] != 'rootfs':
    run('tar','--owner=0','--group=0','-czf',work/'drivers.tar.gz','-C',root,'.')
    if sys.argv[1] != 'boot':
        (work/'drivers.tar.gz').replace(images/'drivers.tar.gz')
(out/'stage.path').write_text(str(work))
if sys.argv[1]=='drivers':sys.exit(0)
from boot import pack
result=work/'release'
result.mkdir()
pack(r,images/'Image.gz',result/'boot.img')
(result/'rootfs.uuid').write_text(str(uid)+'\n')
if sys.argv[1] == 'boot':
    (work/'drivers.tar.gz').rename(result/'drivers.tar.gz')
    (result/'kernel.release').write_text(k+'\n')
    manifest(result, list(result.iterdir()))
    (out/'boot.path').write_text(str(result)+'\n')
    print('Upgrade for installed root:', result)
    sys.exit(0)
print('Fresh staging directory:', work, flush=True)
process = sp.run(['fakeroot', '--', 'bash', 'scripts/image/rootfs.sh', work, str(uid), k])
if process.returncode:
    print(f'Rootfs failed (rc={process.returncode}). Preserved: {work}', file=sys.stderr)
    raise SystemExit(process.returncode)
for dest, digest in firmware.items():
    data = sp.check_output(['debugfs', '-R', f'cat /{dest}', result/'rootfs.ext4'], stderr=sp.PIPE)
    if hashlib.sha256(data).hexdigest() != digest:
        sys.exit(f'Missing or mismatched firmware in rootfs.ext4: /{dest}')
print('Firmware OK:', len(firmware), 'installed files')
manifest(result,[result/n for n in ('rootfs.ext4','boot.img','rootfs.uuid')])
print('Complete image pair:',result)
(out/'release.path').write_text(str(result)+'\n')
