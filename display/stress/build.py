from pathlib import Path as P
import os,json
os.chdir(P(__file__).resolve().parents[2]);d=P('display/stress');s=P('display/gles/render.c').read_text();s=s.replace('int yun_init(', 'static GLuint hud,scene; static GLint ts,ls; static GLfloat tri[]={-1,-1,3,-1,-1,3};\nint yun_init(');s=s.replace('glDisable(GL_DITHER);','''hud=pg;
 GLuint sv=shader(GL_VERTEX_SHADER,"attribute vec2 p; void main(){gl_Position=vec4(p,0.,1.);}");
 GLuint sf=shader(GL_FRAGMENT_SHADER,FRAG_SOURCE);CHECK(sv&&sf);
 scene=glCreateProgram();glAttachShader(scene,sv);glAttachShader(scene,sf);glBindAttribLocation(scene,0,"p");glLinkProgram(scene);glGetProgramiv(scene,GL_LINK_STATUS,&ok);CHECK(ok);
 ts=glGetUniformLocation(scene,"sec");ls=glGetUniformLocation(scene,"layers");CHECK(ts>=0&&ls>=0);
 glDisable(GL_DITHER);'''.replace('FRAG_SOURCE',json.dumps((d/'tunnel.frag').read_text())))
s+='''
int yun_scene(float t,int layers){
 glUseProgram(scene);glUniform1f(ts,t);glUniform1i(ls,layers);
 glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,0,tri);glDrawArrays(GL_TRIANGLES,0,3);
 glUseProgram(hud);glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,7*sizeof(float),vertices);
 CHECK(glGetError()==GL_NO_ERROR);return 0;
}
int yun_frame(unsigned char *dst,int stride){
 static unsigned char pixels[H][W][4];CHECK(stride>=4*W);
 CHECK(yun_read(0,H,pixels)==0);
 for(int y=0;y<H;y++)for(int x=0;x<W;x++){
  unsigned char *p=dst+y*stride+x*4,*q=pixels[y][x];
  p[0]=q[2];p[1]=q[1];p[2]=q[0];p[3]=255;
 }
 return 0;
}
''';(d/'tunnel.c').write_text(s)
b=P('scripts/build_gles_arm.sh').read_text().replace('display/gles/render.c','display/stress/tunnel.c').replace('$b/render.', '$b/tunnel.').replace('/libyun.so','/libtunnel.so');(d/'build-arm.sh').write_text(b.replace('$(dirname "$0")/..','$(dirname "$0")/../..'))
s=P('display/console-v2.py').read_text();kms=s[:s.index('for mod in')].replace("if '--show' not in sys.argv:sys.exit(0)",'').replace("time.sleep(1)","time.sleep(.25)");(d/'kms.py').write_text(kms)
