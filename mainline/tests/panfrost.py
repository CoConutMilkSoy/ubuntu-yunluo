#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Bounded offscreen EGL/GLES2 render and readback on the tablet."""
from ctypes import CDLL, POINTER, byref, c_char_p, c_float, c_int, c_ubyte, c_uint, c_void_p
from pathlib import Path
from time import monotonic, sleep

egl = CDLL("libEGL.so.1")
gl = CDLL("libGLESv2.so.2")
ptr = c_void_p
ints = POINTER(c_int)


def bind(name, result, *args):
    f = getattr(egl, "egl" + name)
    f.restype, f.argtypes = result, args
    return f


def attrs(*values):
    return (c_int * (len(values) + 1))(*values, 0x3038)


display = bind("GetPlatformDisplay", ptr, c_uint, ptr, ptr)(0x31dd, None, None)
assert display and bind("Initialize", c_uint, ptr, ptr, ptr)(display, None, None)
cfg, count = ptr(), c_int()
choose = bind("ChooseConfig", c_uint, ptr, ints, POINTER(ptr), c_int, ints)
assert choose(display, attrs(0x3033, 1, 0x3040, 4, 0x3024, 8, 0x3023, 8, 0x3022, 8),
              byref(cfg), 1, byref(count)) and count.value
surface = bind("CreatePbufferSurface", ptr, ptr, ptr, ints)(
    display, cfg, attrs(0x3057, 1024, 0x3056, 1024))
ctx = bind("CreateContext", ptr, ptr, ptr, ptr, ints)(display, cfg, None, attrs(0x3098, 2))
make_current = bind("MakeCurrent", c_uint, ptr, ptr, ptr, ptr)
assert surface and ctx and make_current(display, surface, surface, ctx)
gl.glGetString.restype = c_char_p
renderer = gl.glGetString(0x1f01)
print(renderer.decode(), flush=True)
assert b"Panfrost" in renderer
gl.glClearColor.argtypes = [c_float] * 4
# Submit real fullscreen shader jobs, then verify their output.
program = gl.glCreateProgram()
for kind, src in (
    (0x8b31, b"attribute vec2 pos;void main(){gl_Position=vec4(pos,0.,1.);}"),
    (0x8b30, b"precision highp float;uniform vec3 rgb;void main(){"
             b"float n=gl_FragCoord.x*0.00001;for(int i=0;i<32;i++)n=sin(n);"
             b"gl_FragColor=vec4(rgb,n+1.);}"),
):
    shader = gl.glCreateShader(kind)
    gl.glShaderSource(shader, 1, byref(c_char_p(src)), None)
    gl.glCompileShader(shader)
    gl.glAttachShader(program, shader)
gl.glBindAttribLocation(program, 0, b"pos")
gl.glLinkProgram(program)
gl.glUseProgram(program)
loc = gl.glGetUniformLocation(program, b"rgb")
assert loc >= 0
verts = (c_float * 6)(-1, -1, 3, -1, -1, 3)
gl.glVertexAttribPointer(0, 2, 0x1406, 0, 0, verts)
gl.glEnableVertexAttribArray(0)
gl.glUniform3f.argtypes = [c_int, c_float, c_float, c_float]
pixel = (c_ubyte * 4)()
freq = Path("/sys/class/devfreq/13000000.gpu/cur_freq")
rates = set()
start = monotonic()
for i in range(400):
    rgb = (i % 2, 1 - i % 2, 0)
    gl.glUniform3f(loc, *rgb)
    gl.glDrawArrays(4, 0, 3)
    gl.glReadPixels(15, 31, 1, 1, 0x1908, 0x1401, pixel)
    assert not gl.glGetError() and list(pixel)[:3] == [v * 255 for v in rgb]
    rates.add(int(freq.read_text()))
    if monotonic() - start > 1.5:
        break
print(i + 1, "readbacks OK", sorted(rates))
assert make_current(display, None, None, None)
bind("Terminate", c_uint, ptr)(display)
sleep(0.6)
print("idle", freq.read_text().strip())
