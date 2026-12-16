import sys,hashlib,base64,subprocess
from pathlib import Path
assert subprocess.run(['fuser','/dev/ttyACM0'],capture_output=True).returncode==1
from lvts_serial import cmd,send,recv
kind=sys.argv[1];assert kind in ['net','hw']
name='yun-'+kind
p=Path('out')/(name+'.tar');h=hashlib.file_digest(p.open('rb'),'sha256').hexdigest()
r=cmd(f"grep -q '^/dev/sdc70 /target ext4 rw' /proc/mounts && grep -q 'Ubuntu 26.04' /target/etc/os-release && test ! -e /target/tmp/{name}.tar && mkdir /target/tmp/{name} && echo DIR''OK");assert 'DIROK' in r
n=4*((p.stat().st_size+2)//3)
send(f"stty raw -echo && (echo START''RX; head -c {n} |base64 -d >/target/tmp/{name}.tar; stty sane; sha256sum /target/tmp/{name}.tar; echo FIN''RX)\r".encode());recv(b'STARTRX')
with p.open('rb') as f:
 while b:=f.read(49152):send(base64.b64encode(b))
assert h in recv(b'FINRX',120)
send(f"tar -xf /target/tmp/{name}.tar -C /target/tmp/{name} && (cd /target/tmp/{name} && sha256sum -c SHA256SUMS >/dev/null) && echo SUM''OK; echo CHECK''END\r".encode());assert 'SUMOK' in recv(b'CHECKEND',160)
