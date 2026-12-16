from pathlib import Path as P
import os,subprocess as sp,shutil,hashlib
os.chdir(P(__file__).resolve().parents[1]);r=P('out/gauge-root');shutil.copytree('out/console-root',r,dirs_exist_ok=True);m=r/'yun/mod/mt6358_battery.ko';sp.run(['toolchains/clang-r416183b/bin/llvm-strip','--strip-debug','out/gauge/mt6358_battery.ko','-o',m],check=True)
exec(P('scripts/check_vic.py').read_text().replace('out/console-root','out/gauge-root'))
paths=sorted(str(p.relative_to(r)) for p in r.rglob('*'));raw=sp.run(['cpio','--quiet','-o','-H','newc','--reproducible','--owner=0:0'],cwd=r,input=('\n'.join(paths)+'\n').encode(),stdout=sp.PIPE,check=True).stdout
exec(P('scripts/pack_vic_lz4.py').read_text().replace('raw=gzip.decompress(img[pos:pos+n]);','').replace('out/console-vic-lz4.img','out/console-vic-gauge.img'))
assert P('out/console-vic-lz4.img').read_bytes()[4096:pos]==data[4096:pos]
