import zipfile,struct,hashlib,base64,io
from pathlib import Path
base=Path(__file__).resolve().parents[2]/'LineageOS_24.0'
def fields(data):
 f=io.BytesIO(data)
 def var():
  x=0
  for i in range(10):
   c=f.read(1)[0];x|=(c&127)<<(7*i)
   if c<128:return x
  raise ValueError()
 while f.tell()<len(data):
  key=var(); w=key&7
  if w==0:v=var()
  elif w==2:v=f.read(var())
  elif w in (1,5):v=f.read(8 if w==1 else 4)
  else:raise ValueError(w)
  yield key>>3,v
with zipfile.ZipFile(next(base.glob('*.zip'))) as z,z.open('payload.bin') as f:
 props=dict(x.split('=',1) for x in z.read('payload_properties.txt').decode().splitlines());m=f.read(int(props['METADATA_SIZE']))
 if hashlib.sha256(m).digest()!=base64.b64decode(props['METADATA_HASH']):raise ValueError('metadata')
 magic,version,n,s=struct.unpack('>4sQQI',m[:24]);assert magic==b'CrAU' and version==2
 for k,p in fields(m[24:24+n]):
  if k!=13:continue
  d=dict(fields(p));name=d[1].decode();inf=dict(fields(d[7]));print(name,inf[1],end=' ')
  if name in ('boot','vendor_boot'):
   if hashlib.sha256(next(base.glob(name+'-*.img')).read_bytes()).digest()!=inf[2]:print('DIFF',inf[2].hex(),end=' ')
   else:print('SHA256 matched',end='')
  print()
 import bz2,lzma
 for k,p in fields(m[24:24+n]):
  if k!=13:continue
  name=dict(fields(p))[1].decode()
  if name not in ('boot','vendor_boot','dtbo'):continue
  inf=dict(fields(dict(fields(p))[7]));buf=bytearray(inf[1]);bs=dict(fields(m[24:24+n])).get(3,4096)
  for key,op in fields(p):
   if key!=8:continue
   d=dict(fields(op));kind=d[1];assert kind in (0,1,6,8),kind
   if kind==6:continue
   f.seek(len(m)+s+d.get(2,0));raw=f.read(d[3]);raw={0:bytes,1:bz2.decompress,8:lzma.decompress}[kind](raw)
   for a,e in fields(op):
    if a==6:
     ext=dict(fields(e));start=bs*ext.get(1,0);size=bs*ext[2];buf[start:start+size]=raw[:size];raw=raw[size:]
  assert hashlib.sha256(buf).digest()==inf[2]
  (base.parent/'ubuntu-yunluo/extracted'/('ota-'+name+'.img')).write_bytes(buf)
  if name!='dtbo':
   old=next(base.glob(name+'-*.img')).read_bytes();print(name,'first difference',next((i for i,(x,y) in enumerate(zip(old,buf)) if x!=y),None),'AVB',old.find(b'AVB0'),buf.find(b'AVB0'))
