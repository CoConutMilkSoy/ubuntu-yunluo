from pathlib import Path
import ctypes as C,struct,re,zlib,gzip
base=Path(__file__).resolve().parents[2] / 'LineageOS_24.0'
def u(b,i):return struct.unpack_from('<I',b,i)[0]
def align(x,n=4096):return (x+n-1)//n*n
def unpack(d):
 assert d[:4]==bytes.fromhex('02214c18')
 lib=C.CDLL('liblz4.so.1');buf=C.create_string_buffer(8<<20);out=bytearray();p=4
 while p<len(d):
  n=u(d,p);p+=4
  if not n:break
  assert n<=len(d)-p
  size=lib.LZ4_decompress_safe(d[p:p+n],buf,n,len(buf));assert size>0
  out.extend(buf.raw[:size]);p+=n
 return out
def files(d):
 p=0
 while p<len(d) and d[p]:
  assert d[p:p+6]==b'070701';s=int(d[p+54:p+62],16);n=int(d[p+94:p+102],16);p+=110
  name=d[p:p+n-1].decode();p=align(p+n,4)
  if name=='TRAILER!!!':break
  yield name,d[p:p+s];p=align(p+s,4)
b=next(base.glob('boot-*.img')).read_bytes();v=next(base.glob('vendor_boot-*.img')).read_bytes()
assert b[:8]==b'ANDROID!' and v[:8]==b'VNDRBOOT' and u(b,40)==u(v,8)==4 and u(v,12)==4096
k=gzip.decompress(b[4096:4096+u(b,8)]);print(re.search(rb'Linux version [0-9][^\0\n]+',k)[0].decode())
a=k.find(b'IKCFG_ST\x1f\x8b');print('ikconfig offset',a)
if a>=0:
 cfg=zlib.decompress(k[a+8:],31).decode()
 for line in cfg.splitlines():
  if re.search('CONFIG_(USB_(CONFIGFS(_ACM|_F_FS|_RNDIS|_ECM)?|GADGET|MTU3|F_ACM|U_SERIAL)|DEVTMPFS|BLK_DEV_INITRD|RD_LZ4|PSTORE_RAM|MODULE_SIG_FORCE|MODVERSIONS|EXT4_FS|CGROUPS|BPF_SYSCALL|USER_NS)(=| )',line):print(line)
r=4096+align(u(b,8));t=4096+align(u(v,24))+align(u(v,2100));print('vendor fragments',u(v,2116),'type',u(v,t+8))
for name,d in [('boot',b[r:r+u(b,12)]),('vendor',v[4096:4096+u(v,24)])]:
 fs=dict(files(unpack(d)));print(name,len(fs),'entries',sum(x.endswith('.ko') for x in fs),'modules')
 for x,data in fs.items():
  if 'modules.load' in x:print(x,[s for s in data.decode().splitlines() if re.search('usb|mtu3|tphy|typec|extcon',s)])
  if x.endswith('modules.dep'):print(*[s for s in data.decode().splitlines() if re.search('mtu3|usb3|extcon-usb',s.split(':')[0])],sep='\n')
  if x.endswith('.ko') and re.search('usb|mtu3|tphy|typec|extcon',x):print(x,re.findall(rb'vermagic=[^\0]+',data)[:1])
