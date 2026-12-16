from pathlib import Path as P
import os,subprocess as sp,shutil,hashlib
os.chdir(P(__file__).resolve().parents[1]);r=P('out/guard-root');shutil.copytree('out/gauge-root',r,dirs_exist_ok=True,symlinks=True)
shutil.copy('out/soc_temp_lvts.ko',r/'yun/mod/soc_temp_lvts.ko')
shutil.copy('out/yun_guard.ko',r/'yun/mod/yun_guard.ko')
with (r/'load.order').open('a') as f:print('soc_temp_lvts.ko','yun_guard.ko',sep='\n',file=f)
exec(P('scripts/check_vic.py').read_text().replace('out/console-root','out/guard-root'))
paths=sorted(str(p.relative_to(r)) for p in r.rglob('*'));raw=sp.run(['cpio','--quiet','-o','-H','newc','--reproducible','--owner=0:0'],cwd=r,input=('\n'.join(paths)+'\n').encode(),stdout=sp.PIPE,check=True).stdout
exec(P('scripts/pack_vic_lz4.py').read_text().replace('raw=gzip.decompress(img[pos:pos+n]);','').replace('out/console-vic-lz4.img','out/console-vic-guard.img'))
assert P('out/console-vic-lz4.img').read_bytes()[4096:pos]==data[4096:pos]
