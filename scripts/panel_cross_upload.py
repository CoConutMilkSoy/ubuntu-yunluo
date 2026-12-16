from panel_serial import cmd,send,recv,P
import base64,hashlib
b=P('scripts/panel_cross.py').read_bytes();compile(b,'panel_test','exec');h=hashlib.sha256(b).hexdigest();data=base64.b64encode(b);s=cmd('cd /root; pwd; id -u');assert b'\n0\r' in s.encode();send(f"stty raw -echo && (echo START''RX; head -c {len(data)} | base64 -d > /root/yun-panel-cross.py; stty sane; sha256sum /root/yun-panel-cross.py; echo FIN''RX)\r".encode());recv(b'STARTRX');send(data);assert h.encode() in recv(b'FINRX');cmd('python3 -I /root/yun-panel-cross.py')
