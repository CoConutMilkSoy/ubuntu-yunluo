from pathlib import Path as P
import subprocess as sp
D=P('extracted/wireless');deps={};order=[];base={x.name:x for x in P('out/persistent-root/yun/mod').glob('*.ko')}
for l in (D/'modules.dep').read_text().splitlines():
 k,v=l.split(':');deps[P(k).name]=[P(x).name for x in v.split()]
def add(n):
 if n in base or n in order:return
 for x in deps.get(n,[]):add(x)
 b=sp.check_output(['toolchains/erofs/usr/bin/dump.erofs','--cat','--path=/lib/modules/'+n,'extracted/ota-vendor_dlkm.img']);assert b.startswith(b'\x7fELF');(D/n).write_bytes(b);order.append(n)
for n in ['wlan_drv_gen4m_6789.ko','bt_drv_connac1x.ko']:add(n)
print('additional',order);syms={v[1]:int(v[0],16) for l in open('out/noble-min/vmlinux.symvers') if (v:=l.split())};bad=[];total=0
for f in list(base.values())+[D/x for x in order]:
 if f.name in order:
  for l in sp.check_output(['modprobe','--show-modversions',str(f.resolve())],text=True).splitlines():
   c,n=l.split();total+=1
   if syms.get(n)!=int(c,16):bad.append((f.name,n))
 for l in sp.run(['modprobe','--show-exports',str(f.resolve())],capture_output=True,text=True).stdout.splitlines():
  c,n=l.split();syms[n]=int(c,16)
print('references',total,'unresolved/CRC differences',len(bad),bad[:8])
