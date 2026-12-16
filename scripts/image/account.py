"""Set a local image password without putting it in the archive, logs or argv."""
import getpass,os,sys,subprocess,shutil
from pathlib import Path
root=Path(sys.argv[1])
row,=[line.split(':') for line in (root/'etc/passwd').read_text().splitlines() if line.startswith('yunluo:')]
assert row[5]=='/home/yunluo' and int(row[2])>=1000 and int(row[3])>0
home=root/'home/yunluo'
shutil.copytree(root/'etc/skel',home,symlinks=True)
for f in [home,*home.rglob('*')]:os.chown(f,int(row[2]),int(row[3]),follow_symlinks=False)
if not sys.stdin.isatty():raise SystemExit('Interactive terminal required for the private image password')
password=getpass.getpass('Image password for yunluo: ')
if not password or password!=getpass.getpass('Repeat password: '):raise SystemExit('Empty or mismatched passwords')
value=subprocess.check_output(['openssl','passwd','-6','-stdin'],input=(password+'\n').encode()).decode().strip()
assert value.startswith('$6$')
p=root/'etc/shadow';assert p.is_file() and not p.is_symlink()
rows=p.read_text().splitlines();i,=[i for i,l in enumerate(rows) if l.startswith('yunluo:')];entry=rows[i].split(':');entry[1]=value;rows[i]=':'.join(entry);p.write_text('\n'.join(rows)+'\n')
