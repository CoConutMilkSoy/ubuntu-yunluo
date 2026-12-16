from panel_serial import cmd,send,recv,P,time
import base64,hashlib
p=P('scripts/wmt_launcher.py');b=p.read_bytes();compile(b,str(p),'exec');h=hashlib.sha256(b).hexdigest();d=base64.b64encode(b)
assert 'READYFORWMT' in cmd("test -c /dev/stpwmt && test ! -e /run/yun-radio/wmt_launcher2.py && echo READY''FORWMT")
send(f"stty raw -echo && (echo START''RX; head -c {len(d)} |base64 -d >/run/yun-radio/wmt_launcher2.py; stty sane; sha256sum /run/yun-radio/wmt_launcher2.py; echo FIN''RX)\r".encode());recv(b'STARTRX');send(d);assert h.encode() in recv(b'FINRX',25)
cmd('systemd-run --unit=yun-wmt-retry /usr/bin/python3 -I -u /run/yun-radio/wmt_launcher2.py');time.sleep(1);s=cmd('systemctl is-active yun-wmt-retry; journalctl -u yun-wmt-retry -n 6 --no-pager');assert 'BTIF ready' in s
