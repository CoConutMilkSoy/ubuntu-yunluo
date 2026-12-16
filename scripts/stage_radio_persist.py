from panel_serial import cmd,send,recv,P
import hashlib,base64
b=P('out/yunluo-radio-persist.tar.gz').read_bytes();digest=hashlib.sha256(b).hexdigest();assert digest=='9964fe2f50f19cc565fc367bc795be1b03fe156c529951bff858625cd5295b17'
s=cmd("grep -q 'yunluo@vt-lab' /proc/version && test -c /dev/tty1 && test -d /sys/module/cfg80211 && mkdir -m 700 /root/yun-radio-install && cd /root/yun-radio-install && echo STAGE''READY");assert 'STAGEREADY' in s
d=base64.b64encode(b);send(f"stty raw -echo && (echo START''RX; head -c {len(d)} |base64 -d >radio.tar.gz; stty sane; sha256sum radio.tar.gz; echo FIN''RX)\r".encode());recv(b'STARTRX');send(d);assert digest.encode() in recv(b'FINRX',35)
assert 'CHECKOK' in cmd("cd /root/yun-radio-install && tar xzf radio.tar.gz && sha256sum --quiet -c SHA256SUMS && echo CHECK''OK")
