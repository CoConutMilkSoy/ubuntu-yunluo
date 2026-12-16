from panel_serial import cmd,send,recv,P
import base64,hashlib,tarfile,io
files=sorted(P('downloads/radio/archives').glob('*.deb'));assert len(files)==11
b=io.BytesIO()
with tarfile.open(fileobj=b,mode='w') as t:
 for p in files:t.add(p,arcname=p.name)
raw=b.getvalue();digest=hashlib.sha256(raw).hexdigest();data=base64.b64encode(raw)
assert 'DIRREADY' in cmd("mkdir -m 700 /dev/shm/yun-radio-debs && cd /dev/shm/yun-radio-debs && echo DIR''READY")
send(f"stty raw -echo && (echo START''RX; head -c {len(data)} |base64 -d > packages.tar; stty sane; sha256sum packages.tar; echo FIN''RX)\r".encode());recv(b'STARTRX');send(data);assert digest.encode() in recv(b'FINRX',45)
s=cmd('tar xf packages.tar && LC_ALL=C apt-get -s --no-remove --no-install-recommends install /dev/shm/yun-radio-debs/*.deb >plan.log 2>&1 && command grep --color=never "upgraded," plan.log');assert '0 upgraded, 11 newly installed, 0 to remove' in s
send(b"LC_ALL=C DEBIAN_FRONTEND=noninteractive apt-get --no-remove --no-install-recommends -y install /dev/shm/yun-radio-debs/*.deb >install.log 2>&1; echo rc=$?; tail -5 install.log; echo RADIO''DONE\r");s=recv(b'RADIODONE',180).decode(errors='replace');print(s);P('logs/radio-install.log').write_text(s)
