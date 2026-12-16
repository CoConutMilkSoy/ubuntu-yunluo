from pathlib import Path as P
import os
os.chdir(P(__file__).resolve().parents[2]);s=P('display/console-v2.py').read_text();a=s.index('cache={}');b=s.index('normal=[');s=s[:a]+'''sys.path.insert(0,str(base))
from backend import Renderer
gpu=Renderer(base/'libyun.so',font)
draw=gpu.text
'''+s[b:];s=s[:s.index(';block=st.pack')]+'''
   gpu.rect(x+3,y+3,114,114,color)
'''+s[s.index('   draw(x+60'):];s=s.replace('def press(x,y):',' gpu.present(buf,pitch)\ndef press(x,y):').replace('slot=0;xy={};active=set();down=False',' gpu.present(buf,pitch)\nslot=0;xy={};active=set();down=False');compile(s,'console-gles','exec');P('display/gles/console-gles.py').write_text(s)
