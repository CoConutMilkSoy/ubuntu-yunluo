import secrets,select,os,time,re
from lvts_serial import cmd,send,fd,P
pw=secrets.token_hex(16).encode()
def wait(mark,sec):
 b=b'';end=time.monotonic()+sec
 while time.monotonic()<end:
  if not select.select([fd],[],[],.5)[0]:continue
  try:x=os.read(fd,8192)
  except BlockingIOError:continue
  if not x:break
  b+=x
  if mark in b:return b
 print(b.replace(pw,b'[redacted]')[-600:]);raise TimeoutError(mark)
assert 'tmpfs /newroot tmpfs' in cmd('grep newroot /proc/mounts')
send(b"stty -echo; echo READY''PW; read -r pass; printf 'yunluo:%s\\n' \"$pass\" | chroot /newroot /usr/sbin/chpasswd; rc=$?; unset pass; stty echo; echo RESULT''PW=$rc\r")
wait(b'READYPW',5);send(pw+b'\r');wait(b'RESULTPW=0',8);print('Account prepared',flush=True)
send(b'touch /tmp/noble-ready && exit\r');wait(b'login:',120);print('Login prompt',flush=True);send(b'yunluo\r');wait(b'assword:',10);send(pw+b'\r');wait(b'$ ',40);print('Login OK',flush=True)
send(b"id; tty; cat /proc/1/comm; head -1 /etc/os-release; findmnt -n -o SOURCE,FSTYPE /; systemctl is-system-running; systemctl --failed --no-pager --no-legend |head -6; echo END''CHECK\r");s=wait(b'ENDCHECK',25).replace(pw,b'[redacted]');print(s.decode(errors='replace'));P('logs/noble-accept.txt').write_bytes(s)
