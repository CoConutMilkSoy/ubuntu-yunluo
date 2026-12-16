from pathlib import Path as P
import tty,os,time,select,subprocess
os.chdir(P(__file__).resolve().parents[1]);d=P('/dev/ttyACM0');assert subprocess.run(['fuser',str(d)],capture_output=True).returncode==1;assert any((p/'product').is_file() and (p/'product').read_text().strip()=='yunluo-console' for p in P('/sys/class/tty/ttyACM0').resolve().parents)
f=os.open(d,os.O_RDWR|os.O_NOCTTY|os.O_NONBLOCK);tty.setraw(f)
def send(b):
 while b:
  if not select.select([],[f],[],6)[1]:raise TimeoutError()
  b=b[os.write(f,b):]
def recv(m,timeout=8):
 b=b'';end=time.monotonic()+timeout
 while m not in b:
  if time.monotonic()>end:raise TimeoutError(b[-100:])
  if select.select([f],[],[],.3)[0]:
   try:x=os.read(f,4096)
   except BlockingIOError:continue
   if not x:raise EOFError()
   b+=x
 return b
send(b'\r');recv(b'yunluo@ubuntu:')
def cmd(s):
 send((s+"; echo YUN''DONE\r").encode());out=recv(b'YUNDONE').decode(errors='replace');print(out);return out
