from backend import Renderer
from pathlib import Path as P
import struct as st,os
os.chdir(P(__file__).resolve().parents[2]);font=P('display/font.bin').read_bytes();w,h,pitch=1200,2000,4800
cpu=P('display/console-v2.py').read_text();gpu_src=P('display/gles/console-gles.py').read_text();buf=bytearray(pitch*h);exec(cpu[cpu.index('cache={}'):cpu.index('def press')]);keyboard();rows=['Ubuntu 24.04.5 LTS  yunluo login:', ''.join(chr(i) for i in range(32,92)),''.join(chr(i) for i in range(92,127))]
for i,x in enumerate(rows):draw(0,40*i,x.ljust(60))
ref=buf;buf=bytearray(pitch*h);gpu=Renderer(P('out/libyun-test.so').resolve(),font,True);draw=gpu.text;exec(gpu_src[gpu_src.index('normal=['):gpu_src.index('def press')]);keyboard()
for i,x in enumerate(rows):draw(0,40*i,x.ljust(60))
gpu.present(buf,pitch);bad=sum(ref[i::4]!=buf[i::4] for i in range(3));print('RGB channel mismatches:',bad);assert not bad
