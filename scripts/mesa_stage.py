from panel_serial import cmd,send,recv,P
import base64,hashlib,tarfile,io
files=sorted(P('downloads/mesa/archives').glob('*.deb'));assert len(files)==43
b=io.BytesIO()
with tarfile.open(fileobj=b,mode='w') as t:
 for p in files:t.add(p,arcname=p.name)
raw=b.getvalue();digest=hashlib.sha256(raw).hexdigest();data=base64.b64encode(raw)
assert 'DIRREADY' in cmd("mkdir -m 700 /dev/shm/yun-mesa && cd /dev/shm/yun-mesa && echo DIR''READY")
send(f"stty raw -echo && (echo START''RX; head -c {len(data)} |base64 -d > packages.tar; stty sane; sha256sum packages.tar; echo FIN''RX)\r".encode());recv(b'STARTRX');send(data);assert digest.encode() in recv(b'FINRX',45);print('hash verified',digest)
s=cmd('tar xf packages.tar && LC_ALL=C apt-get -s --no-remove --no-install-recommends --no-download install ./*.deb >plan.log 2>&1; echo rc=$?; grep "upgraded," plan.log; tail -3 plan.log');assert '0 upgraded, 43 newly installed, 0 to remove' in s
