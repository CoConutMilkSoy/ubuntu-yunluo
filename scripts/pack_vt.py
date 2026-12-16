from pathlib import Path as P
import os,struct,gzip,hashlib,zlib
os.chdir(P(__file__).resolve().parents[1]);b=P('out/noble-persistent.img').read_bytes();assert hashlib.sha256(b).hexdigest()=='f9f8119e8bf1141241e377adfa402bca533c6eb9ab22df608ddada3035da6b62'
h=bytearray(b[:4096]);assert h[:8]==b'ANDROID!' and struct.unpack_from('<I',h,40)[0]==4 and struct.unpack_from('<I',h,1580)[0]==0
size,rs=struct.unpack_from('<II',h,8);align=lambda n:(n+4095)//4096*4096
ram=b[4096+align(size):];assert ram[:4]==bytes.fromhex('02214c18') and len(ram)==align(rs)
k=P('out/noble-vt/arch/arm64/boot/Image.gz').read_bytes();v=gzip.decompress(k);assert v==P('out/noble-vt/arch/arm64/boot/Image').read_bytes() and b'yunluo@vt-lab' in v
cfg=zlib.decompress(v[v.index(b'IKCFG_ST\x1f\x8b')+8:],31);assert all(line in cfg.splitlines() for line in [b'CONFIG_VT=y',b'CONFIG_VT_CONSOLE=y',b'CONFIG_DUMMY_CONSOLE=y'])
struct.pack_into('<I',h,8,len(k));out=P('out/noble-persistent-vt.img');img=h+k+bytes(align(len(k))-len(k))+ram;assert len(img)<67108864;out.write_bytes(img);assert out.read_bytes()[4096+align(len(k)):]==ram;print(len(img),'bytes; ramdisk unchanged, VT verified')
