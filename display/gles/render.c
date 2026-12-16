#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#define W 1200
#define H 2000
#define CHECK(c) do {if(!(c)){fprintf(stderr,"line %d: %s EGL=%x GL=%x\n",__LINE__,#c,eglGetError(),glGetError());return -1;}}while(0)
static GLuint shader(GLenum type,const char *src){
 GLuint s=glCreateShader(type);glShaderSource(s,1,&src,NULL);glCompileShader(s);GLint ok;glGetShaderiv(s,GL_COMPILE_STATUS,&ok);if(!ok){char log[1024];glGetShaderInfoLog(s,sizeof log,NULL,log);fprintf(stderr,"%s\n",log);return 0;}return s;
}
static GLfloat vertices[4096*6*7];static unsigned used;
static void flush_batch(void){if(used)glDrawArrays(GL_TRIANGLES,0,used);used=0;}
static void rect(int x,int y,int w,int h,int g,uint32_t color){
 if(used+6>4096*6)flush_batch();
 const int corners[]={0,1,2,2,1,3};
 for(int i=0;i<6;i++){
  int a=corners[i]&1,b=corners[i]>>1;
  GLfloat *p=vertices+7*used++;
  p[0]=x+a*w;p[1]=y+b*h;
  p[2]=(g%10+a)*.1f;p[3]=(g/10+b)*.1f;
  p[4]=((color>>16)&255)/255.f;p[5]=((color>>8)&255)/255.f;p[6]=(color&255)/255.f;
 }
}
int yun_init(const uint8_t *font,int preview){
 EGLDisplay d=eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA,EGL_DEFAULT_DISPLAY,NULL);CHECK(d!=EGL_NO_DISPLAY && eglInitialize(d,NULL,NULL));
 EGLint ca[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES2_BIT,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_NONE};EGLConfig cfg;EGLint n;
 CHECK(eglChooseConfig(d,ca,&cfg,1,&n)&&n==1);EGLint sz[]={EGL_WIDTH,W,EGL_HEIGHT,H,EGL_NONE};EGLSurface s=eglCreatePbufferSurface(d,cfg,sz);CHECK(s!=EGL_NO_SURFACE);
 EGLint attr[]={EGL_CONTEXT_CLIENT_VERSION,2,EGL_NONE};EGLContext c=eglCreateContext(d,cfg,EGL_NO_CONTEXT,attr);CHECK(c!=EGL_NO_CONTEXT&&eglMakeCurrent(d,s,s,c));
 const char *renderer=(const char*)glGetString(GL_RENDERER);CHECK(renderer);fprintf(stderr,"GL_RENDERER=%s\n",renderer);
 if(!preview)CHECK(strstr(renderer,"Panfrost")&&strstr(renderer,"G57"));
 GLuint v=shader(GL_VERTEX_SHADER,"attribute vec2 p;attribute vec2 uv;attribute vec3 color;varying highp vec2 t;varying highp vec3 rgb;void main(){gl_Position=vec4(p/vec2(600.,1000.)-1.,0.,1.);t=uv;rgb=color;}");
 GLuint f=shader(GL_FRAGMENT_SHADER,"precision highp float;varying vec2 t;varying vec3 rgb;uniform sampler2D atlas;void main(){if(texture2D(atlas,t).r<0.5)discard;gl_FragColor=vec4(rgb,1.);}");CHECK(v&&f);
 GLuint pg=glCreateProgram();glAttachShader(pg,v);glAttachShader(pg,f);glBindAttribLocation(pg,0,"p");glBindAttribLocation(pg,1,"uv");glBindAttribLocation(pg,2,"color");glLinkProgram(pg);GLint ok;glGetProgramiv(pg,GL_LINK_STATUS,&ok);CHECK(ok);glUseProgram(pg);
 unsigned char atlas[200*400]={0};
 for(int g=0;g<96;g++)for(int y=0;y<40;y++)for(int x=0;x<20;x++)atlas[(g/10*40+y)*200+g%10*20+x]=(g==95||(font[g*120+y*3+x/8]&(128>>(x%8))))?255:0;
 GLuint tex;glGenTextures(1,&tex);glBindTexture(GL_TEXTURE_2D,tex);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);glTexImage2D(GL_TEXTURE_2D,0,GL_LUMINANCE,200,400,0,GL_LUMINANCE,GL_UNSIGNED_BYTE,atlas);
 for(int i=0;i<3;i++){glEnableVertexAttribArray(i);glVertexAttribPointer(i,i==2?3:2,GL_FLOAT,GL_FALSE,7*sizeof(float),vertices+i*2);}
 glDisable(GL_DITHER);glViewport(0,0,W,H);glClearColor(0,0,0,1);glClear(GL_COLOR_BUFFER_BIT);CHECK(glGetError()==GL_NO_ERROR);return 0;
}
void yun_rect(int x,int y,int w,int h,uint32_t color){rect(x,y,w,h,95,color);}
void yun_text(int x,int y,const char *s,uint32_t fg,uint32_t bg){
 rect(x,y,20*strlen(s),40,95,bg);for(;*s;s++,x+=20)if(*s!=' ')rect(x,y,20,40,(*s>=32&&*s<=126)?*s-32:31,fg);
}
int yun_read(int y,int height,void *out){CHECK(y>=0&&height>0&&y<=H-height);flush_batch();glReadPixels(0,y,W,height,GL_RGBA,GL_UNSIGNED_BYTE,out);CHECK(glGetError()==GL_NO_ERROR);return 0;}
