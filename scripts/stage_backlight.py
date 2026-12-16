from panel_serial import cmd,send,recv,P
import base64,hashlib
b=P('out/yun_backlight.ko').read_bytes();h=hashlib.sha256(b).hexdigest();data=base64.b64encode(b)
assert 'BLREADY' in cmd("test ! -e /run/yun_backlight.ko && test ! -d /sys/module/yun_backlight && grep -q 'yunluo@vt-lab' /proc/version && echo BL''READY")
send(f"stty raw -echo && (echo START''RX; head -c {len(data)} |base64 -d > /run/yun_backlight.ko; stty sane; sha256sum /run/yun_backlight.ko; echo FIN''RX)\r".encode());recv(b'STARTRX');send(data);assert h.encode() in recv(b'FINRX',25);print('verified',h)
