"""Extract the zstd ARM64 Image from a verified Ubuntu UKI."""
import ctypes as C
from pathlib import Path
import struct,sys
b=Path(sys.argv[1]).read_bytes()
o=struct.unpack_from('<I',b,60)[0]
if b[o:o+4]!=b'PE\0\0':raise SystemExit('Expected a PE kernel')
a=o+24+struct.unpack_from('<H',b,o+20)[0]
sections=[a+i*40 for i in range(struct.unpack_from('<H',b,o+6)[0])]
j,=[v for v in sections if b[v:v+8].rstrip(b'\0')==b'.linux']
size,start=struct.unpack_from('<II',b,j+16)
payload=b[start:start+size];data=payload[payload.index(bytes.fromhex('28b52ffd')):]
lib=C.CDLL('libzstd.so.1');lib.ZSTD_findFrameCompressedSize.restype=C.c_size_t;lib.ZSTD_decompress.restype=C.c_size_t
n=lib.ZSTD_findFrameCompressedSize(data,len(data));buf=C.create_string_buffer(128<<20)
if n>len(data):raise SystemExit('Invalid zstd frame')
z=lib.ZSTD_decompress(buf,len(buf),data,n)
if z>len(buf) or buf[56:60]!=b'ARMd':raise SystemExit('Invalid ARM64 kernel')
Path(sys.argv[2]).write_bytes(buf[:z]);print('ARM64 Image:',z)
