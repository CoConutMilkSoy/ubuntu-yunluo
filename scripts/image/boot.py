"""Android boot v4, gzip kernel and legacy LZ4 initramfs."""
import ctypes as C
import gzip, struct, subprocess
from pathlib import Path


def pack(tree, kernel, target, *, build_identity=b'yunluo@resolute-lab'):
    paths = sorted(str(f.relative_to(tree)) for f in tree.rglob('*'))
    raw = subprocess.check_output(['cpio', '--quiet', '-o', '-H', 'newc',
        '--reproducible', '--owner=0:0'], cwd=tree, input=('\n'.join(paths)+'\n').encode())
    data = kernel.read_bytes()
    if build_identity not in gzip.decompress(data):
        raise ValueError("Unexpected kernel build identity")
    header = bytearray(Path('runtime/boot-v4.header').read_bytes())
    assert len(header)==4096 and header[:8]==b'ANDROID!'
    assert struct.unpack_from('<I', header, 40)[0]==4 and not any(header[1580:1584])
    lib = C.CDLL('liblz4.so.1')
    size = 8 << 20
    buf = C.create_string_buffer(lib.LZ4_compressBound(size))
    check = C.create_string_buffer(size)
    ram = bytearray.fromhex('02214c18')
    for i in range(0, len(raw), size):
        block = raw[i:i+size]
        n = lib.LZ4_compress_default(block, buf, len(block), len(buf))
        assert n > 0 and lib.LZ4_decompress_safe(buf,check,n,size)==len(block)
        assert check.raw[:len(block)] == block
        ram += struct.pack('<I', n) + buf.raw[:n]
    struct.pack_into('<II', header, 8, len(data), len(ram))
    image = header + data + bytes(-len(data)%4096) + ram + bytes(-len(ram)%4096)
    assert len(image) <= 64 << 20
    target.write_bytes(image)
    print('boot v4, LZ4 roundtrip OK:',len(image))
