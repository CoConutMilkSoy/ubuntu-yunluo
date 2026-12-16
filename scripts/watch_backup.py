import subprocess as sp, pathlib, time, hashlib, os
root=pathlib.Path(__file__).resolve().parents[1];fb=root.parent/'tools/platform-tools/fastboot';dest=root/'backups/b-before-probe';dest.mkdir(exist_ok=True,parents=True)
def cmd(*args,timeout=4):return sp.check_output([fb,*args],stderr=sp.STDOUT,timeout=timeout,text=True)
def check(k,v):
 if f'{k}: {v}' not in cmd('getvar',k).splitlines():raise RuntimeError(k)
for i in range(300):
 time.sleep(3)
 if len(cmd('devices').splitlines())!=1:continue
 if 'is-userspace: yes' not in cmd('getvar','is-userspace').splitlines():continue
 check('product','yunluo');check('current-slot','a');break
else:raise SystemExit('fastbootd timeout')
lines=[]
for name,mb,magic in [('boot_b',64,b'ANDROID!'),('vendor_boot_b',64,b'VNDRBOOT'),('dtbo_b',32,bytes.fromhex('d7b7ab1e'))]:
 tmp=dest/(name+'.partial');target=dest/(name+'.img')
 if target.exists() and target.stat().st_size:raise RuntimeError('existing backup')
 try:print(cmd('fetch',name,tmp,timeout=90),flush=True)
 except sp.CalledProcessError as e:raise SystemExit(e.output)
 data=tmp.read_bytes()
 if len(data)!=mb*1024**2 or not data.startswith(magic):raise RuntimeError('invalid '+name)
 os.replace(tmp,target);lines.append(hashlib.sha256(data).hexdigest()+'  '+str(target.relative_to(root)))
(root/'logs/backup-b.sha256').write_text('\n'.join(lines)+'\n');print('verified sizes and headers')
