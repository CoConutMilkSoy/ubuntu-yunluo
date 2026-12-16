from panel_serial import cmd,send,recv,P
import hashlib,base64,re
assert "ROOTCHECK" in cmd("test $(id -u) = 0 && echo ROOT''CHECK")
assert '5.10.243-android12-9-gd92da041e3ad' in cmd('uname -r')
assert 'STAGEDIR' in cmd("cd /root && mkdir -m 700 yun-panel-stage && cd yun-panel-stage && echo STAGE''DIR")
files=[P('display')/x for x in ('console.py','font.bin','yunluo-console.service')]+sorted(P('out/panel-test').glob('*.ko'))+sorted(P('out/panel-test').glob('*.bin'))
assert len(files)==7
for path in files:
 name=path.name;assert re.fullmatch('[a-zA-Z0-9_.-]+',name)
 data=path.read_bytes();digest=hashlib.sha256(data).hexdigest();encoded=base64.b64encode(data)
 send(f"stty raw -echo && (echo START''RX; head -c {len(encoded)} | base64 -d > {name}; stty sane; sha256sum {name}; echo FIN''RX)\r".encode());recv(b'STARTRX');send(encoded);assert digest.encode() in recv(b'FINRX',30);print(name,'verified')
cmd('python3 -I -m py_compile console.py && systemd-analyze verify ./yunluo-console.service; echo verify_rc=$?')
