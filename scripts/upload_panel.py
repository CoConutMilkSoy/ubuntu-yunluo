from ubuntu_serial import cmd,send,recv,P
import hashlib,base64
assert 'DIRREADY' in cmd("mkdir -m 700 ~/yunluo-panel && echo DIR''READY")
for n in ['xiaomi_touch.ko','nt36523_touch.ko','novatek_nt36523_L83_fw01.bin','novatek_nt36523_L83_fw02.bin']:
 b=(P('out/panel-test')/n).read_bytes();h=hashlib.sha256(b).hexdigest();payload=base64.b64encode(b)
 send(f"stty raw -echo && (echo START''RX; head -c {len(payload)} | base64 -d > ~/yunluo-panel/{n}; stty sane; sha256sum ~/yunluo-panel/{n}; echo FIN''RX)\r".encode());recv(b'STARTRX');send(payload);s=recv(b'FINRX',25);assert h.encode() in s;print(n,'verified')
