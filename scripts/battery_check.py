from pathlib import Path
import subprocess as sp, re, json, datetime, tempfile
root=Path(__file__).resolve().parents[1]
def adb(*args):return sp.check_output([root.parent/'tools/platform-tools/adb','-d','shell',*args],text=True,timeout=10).strip()
if adb('getprop','ro.product.device')!='yunluo':raise RuntimeError('wrong device')
raw=adb('dumpsys','battery')
if 'updates stopped' in raw.lower():raise RuntimeError('battery simulation active')
def field(key):return re.search(r'^\s*'+key+r': (\S+)',raw,re.M)[1]
status={'1':'Unknown','2':'Charging','3':'Discharging','4':'Not charging','5':'Full'}[field('status')]
data={'battery/capacity':int(field('level')),'battery/voltage_now':1000*int(field('voltage')),'battery/temp':int(field('temperature')),'battery/status':status,'usb/online':{'true':1,'false':0}[field('USB powered')]}
record={'time':datetime.datetime.now().astimezone().isoformat(),'source':'yunluo Android BatteryService','values':data}
with (root/'logs/battery-android.jsonl').open('a') as f:print(json.dumps(record),file=f)
print(record)
with tempfile.TemporaryDirectory(dir=root/'logs') as d:
 def test(fields):
  for name,val in fields.items():
   p=Path(d)/name;p.parent.mkdir(exist_ok=True);p.write_text(str(val)+'\n')
  return sp.check_output(['qemu-aarch64',root/'initramfs/bin/busybox','sh',root/'initramfs/bin/battery',d],text=True).strip()
 print('ARM64 replay:',test(data))
 assert test({'battery/temp':-5,'usb/online':0,'battery/status':'Discharging'}).endswith('temperature=-0.5C status=Discharging usb_online=0')
