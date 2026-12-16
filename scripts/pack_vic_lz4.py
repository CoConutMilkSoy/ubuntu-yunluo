from pathlib import Path as P
import ctypes as C,struct,gzip,os,subprocess as sp,hashlib
os.chdir(P(__file__).resolve().parents[1]);img=P('out/console-vic.img').read_bytes();k,n=struct.unpack_from('<II',img,8);pos=4096+((k+4095)//4096)*4096;raw=gzip.decompress(img[pos:pos+n]);magic=bytes.fromhex('02214c18');size=8<<20;lib=C.CDLL('liblz4.so.1');tmp=C.create_string_buffer(lib.LZ4_compressBound(size));ram=bytearray(magic)
for i in range(0,len(raw),size):
 x=raw[i:i+size];s=lib.LZ4_compress_default(x,tmp,len(x),len(tmp));assert s>0;ram+=struct.pack('<I',s)+tmp.raw[:s]
h=bytearray(img[:pos]);struct.pack_into('<I',h,12,len(ram));out=P('out/console-vic-lz4.img');data=h+ram+bytes(-len(ram)%4096);assert len(data)<67108864 and data[4096:pos]==img[4096:pos];stream=P('extracted/vendor/ramdisk.lz4').read_bytes()+data[pos:pos+len(ram)];i=0;dec=bytearray()
while i<len(stream):
 if stream[i:i+4]==magic:i+=4;continue
 z=struct.unpack_from('<I',stream,i)[0];i+=4;assert 0<z<=len(tmp) and i+z<=len(stream);s=lib.LZ4_decompress_safe(stream[i:i+z],tmp,z,size);assert s>0;dec.extend(tmp.raw[:s]);i+=z
assert dec==P('extracted/vendor/ramdisk.cpio').read_bytes()+raw;assert b'#!/yun/sh' in raw;out.write_bytes(data);print('roundtrip OK',len(raw),len(ram),len(data),hashlib.sha256(data).hexdigest())
