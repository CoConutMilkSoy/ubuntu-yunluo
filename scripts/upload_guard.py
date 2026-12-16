import os,tty,time,select,base64,hashlib,pathlib,re
root=pathlib.Path(__file__).resolve().parents[1];os.chdir(root);assert (pathlib.Path('/sys/bus/usb/devices/1-2/product')).read_text().strip()=='yunluo-console';assert pathlib.Path('logs/guard.sha256').read_text().split()[0]==hashlib.sha256(pathlib.Path('out/yun_guard.ko').read_bytes()).hexdigest()
f=os.open('/dev/ttyACM0',os.O_RDWR|os.O_NOCTTY|os.O_NONBLOCK);tty.setraw(f)
def send(x):
 while x:
  select.select([],[f],[],5);x=x[os.write(f,x):]
def until(mark,sec=12):
 b=b'';end=time.monotonic()+sec
 while mark not in b:
  if time.monotonic()>end:raise TimeoutError(b[-150:])
  if select.select([f],[],[],.25)[0]:
   try:b+=os.read(f,4096)
   except BlockingIOError:pass
 s=b.decode(errors='replace');print(s[-950:],flush=True);return s
send(b'\r');until(b'yunluo# ')
send(b'/yun/battery; cat /sys/class/thermal/thermal_zone0/temp; cat /sys/devices/system/cpu/cpufreq/policy*/scaling_max_freq; echo PROBE\'\'END\r');s=until(b'PROBEEND');t=re.findall(rb'(?m)^(-?\d+)\r?$',s.encode());assert len(t)==3 and 0<int(t[0])<70000 and t[1:]==[b"2000000",b"2200000"], t
module=pathlib.Path('out/yun_guard.ko').read_bytes();digest=hashlib.sha256(module).hexdigest();payload=base64.encodebytes(module);n=payload.count(b'\n');send(f"stty -echo; echo START''GUARD; head -n {n} |base64 -d >/tmp/yun_guard.ko; stty echo; sha256sum /tmp/yun_guard.ko; echo DONE''GUARD\r".encode());until(b'STARTGUARD');send(payload);s=until(b'DONEGUARD',25);assert digest in s;print('UPLOAD SHA256 VERIFIED',digest)
