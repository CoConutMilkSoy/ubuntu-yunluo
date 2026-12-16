from pathlib import Path as P
import hashlib,shutil,subprocess as sp,os
os.chdir(P(__file__).resolve().parents[1]);root=P('out/persist-gpu');m=root/'modules';g=root/'gles';m.mkdir(exist_ok=True);g.mkdir(exist_ok=True)
order=P('logs/gpu-order.txt').read_text().splitlines();order.remove('mali_kbase_mt6789.ko');order+=['mcupm.ko','fhctl.ko'];assert len(order)==len(set(order))==20
for n in order:shutil.copyfile(P('extracted/gpu')/n,m/n)
for n in ('scheduler/gpu-sched.ko','panfrost/panfrost.ko'):
 p=P('out/panfrost-mt6789')/n;shutil.copyfile(p,m/p.name);order.append(p.name)
assert not any('kbase' in p.name for p in m.iterdir());assert len(list(m.glob('*.ko')))==22
for n in ['display/gles/backend.py','display/gles/console-gles.py','out/mesa-arm64/libyun.so','display/font.bin']:shutil.copyfile(n,g/P(n).name)
for n in ['display/prime/primekms.py','display/prime/stress_prime.py','out/mesa-arm64/libprime.so','display/font.bin']:
 (root/'benchmark').mkdir(exist_ok=True);shutil.copyfile(n,root/'benchmark'/P(n).name)
(root/'load.order').write_text('\n'.join(order)+'\n');release=P('out/noble-min/include/config/kernel.release').read_text().strip();assert release=='5.10.243-android12-9-gd92da041e3ad'
for f in m.glob('*.ko'):
 assert sp.check_output(['modinfo','-F','vermagic',str(f.resolve())],text=True).startswith(release+' ')
p=P('../任务书.txt');s=p.read_text().replace('[ ] 实现 GPU 硬件加速','[x] 实现 GPU 硬件加速（Mali-G57 / Panfrost、GLES 终端与 DMA-BUF 双缓冲压测通过）').replace('内存启动及登录已验证；内置 EXT4 启动至串口登录提示','内置 EXT4 启动、systemd 和本地登录已验证');assert s.count('[x]')==7;p.write_text(s);print('verified',len(order),'modules; 7/11')
