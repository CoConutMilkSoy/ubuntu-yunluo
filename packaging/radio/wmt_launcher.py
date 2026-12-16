import os,fcntl,struct,select,hashlib
from pathlib import Path
fw=Path('/vendor/firmware')
expected={'bt':(0,'3234ab34b2b31f41f95d374346c5679c916e21fcc80be2ea526ff5d3a2097d69'),'wifi':(3,'8b5e8b54782568f3f10cdb484db0c83f1256c0222b917a9aec0b68dff215beea'),'mcu':(4,'97c34ee277bb8bf49cc98dc7c7b723c0ca4266fed7b43c35fe01db70da88760c')}
def require(cond):
 if not cond:raise RuntimeError('WMT verification failed')
fd=os.open('/dev/stpwmt',os.O_RDWR)
info=lambda i:fcntl.ioctl(fd,0x8004a00c,i)
require(info(0)==0x6789)
with open('/dev/wmtdetect','rb',buffering=0) as det:require(fcntl.ioctl(det,0x80047709,0)==0x6631)
patches=[]
for part,(kind,digest) in expected.items():
 name=f'soc2_2_ram_{part}_1d_1_hdr.bin';b=(fw/name).read_bytes();require(hashlib.sha256(b).hexdigest()==digest and b[16:20]==b'ALPS' and b[31]==kind);patches.append(struct.pack('<I4s256s',kind,b'\0'+b[25:28],name.encode()))
require(fcntl.ioctl(fd,0x4004a005,0x23)==0);print('BTIF ready',flush=True)
Path('/run/yun-radio/ready').touch()
while True:
 select.select([fd],[],[]);q=os.read(fd,255).rstrip(b'\0');print('request',repr(q[:50]),flush=True)
 if q!=b'srh_rom_patch':os.write(fd,b'fail');raise SystemExit(1)
 ip,version=info(3),info(2);print('versions',hex(ip),hex(version),flush=True)
 if ip!=0x100c0000 or version&65535!=0x8a00:os.write(fd,b'fail');raise SystemExit(1)
 for patch in patches:
  require(len(patch)==264)
  rc=fcntl.ioctl(fd,0x4008a01f,bytearray(patch),True)
  print('firmware type',patch[0],'ioctl status',rc,flush=True)
  require(rc==0)
 os.write(fd,b'ok');print('matching firmware registered',flush=True)
