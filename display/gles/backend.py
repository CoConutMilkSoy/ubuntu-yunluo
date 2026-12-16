import ctypes as C
class Renderer:
 def __init__(self,so,font,preview=False):
  if len(font)!=11400:raise ValueError('font')
  self.lib=C.CDLL(str(so));self.lib.yun_init.argtypes=[C.c_char_p,C.c_int];self.lib.yun_rect.restype=self.lib.yun_text.restype=None
  if self.lib.yun_init(font,int(preview)):raise RuntimeError('EGL init or renderer check failed')
  self.a=2000;self.b=0
 def dirty(self,y,h):self.a=min(self.a,y);self.b=max(self.b,y+h)
 def text(self,x,y,text,fg=0xffe8eef7,bg=0xff101822):
  if not (0<=x<1200 and 0<=y<=1960):return
  self.lib.yun_text(x,y,text[:(1200-x)//20].encode('ascii','replace'),fg,bg);self.dirty(y,40)
 def rect(self,x,y,w,h,color):self.lib.yun_rect(x,y,w,h,color);self.dirty(y,h)
 def present(self,buf,pitch):
  if self.a>=self.b:return
  a,b=self.a,self.b;data=bytearray(4800*(b-a));ptr=(C.c_ubyte*len(data)).from_buffer(data)
  if self.lib.yun_read(a,b-a,ptr):raise RuntimeError('GL readback failed')
  data[0::4],data[2::4]=data[2::4],data[0::4]
  if pitch==4800:buf[a*pitch:b*pitch]=data
  else:
   for i in range(b-a):buf[(a+i)*pitch:(a+i)*pitch+4800]=data[4800*i:4800*(i+1)]
  self.a=2000;self.b=0
