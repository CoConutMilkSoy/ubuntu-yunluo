from panel_serial import cmd,send,recv,P
import base64,hashlib,re
from gpu_audit import order,bad,D
assert not bad and len(order)==19 and all(re.fullmatch(r'[a-z0-9_-]+\.ko',n) for n in order)
assert 'GPUSTAGEDIR' in cmd("mkdir -m 700 /dev/shm/yun-gpu && cd /dev/shm/yun-gpu && echo GPU''STAGEDIR")
for n in order:
 b=(D/n).read_bytes();data=base64.b64encode(b);sha=hashlib.sha256(b).hexdigest();send(f"stty raw -echo && (echo START''RX; head -c {len(data)} | base64 -d > {n}; stty sane; sha256sum {n}; echo FIN''RX)\r".encode());recv(b'STARTRX');send(data);assert sha.encode() in recv(b'FINRX',25)
P('logs/gpu-order.txt').write_text('\n'.join(order)+'\n');print('19 modules verified')
