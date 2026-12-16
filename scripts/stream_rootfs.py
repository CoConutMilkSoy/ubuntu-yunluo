import hashlib,base64,os,select,time
from pathlib import Path
root=Path(__file__).resolve().parents[1];os.chdir(root)
src=next(Path('downloads/noble').glob('*root.tar.xz'));data=src.read_bytes();digest=hashlib.sha256(data).hexdigest();assert digest=='5a13bd709bf2e17de4fc81da0c43f639b0fa9827a40aa8708f4f8e16c07c1c4e'
from lvts_serial import cmd,send,recv
assert 'yunluo@noble-lab' in cmd('cat /proc/version')
assert 'RXFREE' in cmd("test ! -e /tmp/noble-root.tar.xz && echo RX''FREE")
payload=base64.b64encode(data);n=len(payload)
send(f"stty raw -echo && (echo NOBLE''START; head -c {n} |base64 -d >/tmp/noble-root.tar.xz; stty sane; sha256sum /tmp/noble-root.tar.xz; echo NOBLE''DONE)\r".encode());recv(b'NOBLESTART')
for i in range(0,n,65536):
 send(payload[i:i+65536]);
 if i%16777216==0:print('sent MiB',i//1048576,flush=True)
assert digest in recv(b'NOBLEDONE',90);print('rootfs verified')
