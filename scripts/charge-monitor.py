import hashlib,base64
from lvts_serial import P,cmd,send,recv,time
b=P('scripts/charge-sample.sh').read_bytes();h=hashlib.sha256(b).hexdigest();data=base64.encodebytes(b);n=data.count(b'\n');assert 'FREEFILE' in cmd("test ! -e /tmp/charge1.csv && echo FREE''FILE")
send(f"stty -echo; echo BEGIN''RX; head -n {n} |base64 -d >/tmp/charge-sample.sh; stty echo; sha256sum /tmp/charge-sample.sh; echo FIN''RX\r".encode());recv(b'BEGINRX');send(data);assert h in recv(b'FINRX');cmd('sh -n /tmp/charge-sample.sh && echo syntax_ok')
cmd('setsid sh /tmp/charge-sample.sh </dev/null >/tmp/charge1.csv 2>/tmp/charge1.err');time.sleep(3);cmd('tail -4 /tmp/charge1.csv; head -2 /tmp/charge1.err')
