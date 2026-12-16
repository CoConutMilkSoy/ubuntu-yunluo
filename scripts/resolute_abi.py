from pathlib import Path as P
import sys,subprocess as sp,collections
mods=sorted([m for d in ['out/persistent-root/yun/mod','out/persist-gpu/modules','out/panel-test','extracted/wireless'] for m in P(d).glob('*.ko')]+[P('out/yun_backlight.ko')]);assert len(mods)==187
exports={};refs=[]
for m in mods:
 for opt in ['--show-exports','--show-modversions']:
  r=sp.run(['modprobe',opt,str(m.resolve())],capture_output=True,text=True)
  if opt=='--show-modversions':r.check_returncode();assert r.stdout.strip()
  for line in r.stdout.splitlines():
   c,n=line.split();c=int(c,16)
   if opt=='--show-exports':exports.setdefault(n,c)
   else:refs.append((str(m),n,c))
assert len(refs)==9210
for name in sys.argv[1:]:
 s=exports.copy();s.update({l.split()[1]:int(l.split()[0],16) for l in P('out',name,'vmlinux.symvers').read_text().splitlines()});bad=[(m,n,hex(c),hex(s[n]) if n in s else 'missing') for m,n,c in refs if s.get(n)!=c];P('logs',name+'-abi.tsv').write_text('module\tsymbol\trequired\tprovided\n'+''.join('\t'.join(row)+'\n' for row in bad));print(name,'refs',len(refs),'bad',len(bad),'affected',len(set(x[0] for x in bad)),'module_layout',sum(x[1]=='module_layout' for x in bad),flush=True)
