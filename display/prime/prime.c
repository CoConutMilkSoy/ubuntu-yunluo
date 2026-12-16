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
static GLuint hud,scene; static GLint ts,ls; static GLfloat tri[]={-1,-1,3,-1,-1,3};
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
 hud=pg;
 GLuint sv=shader(GL_VERTEX_SHADER,"attribute vec2 p; void main(){gl_Position=vec4(p,0.,1.);}");
 GLuint sf=shader(GL_FRAGMENT_SHADER,"precision highp float;\nuniform float sec;\nuniform int layers;\nconst float TAU=6.2831853;\nvec3 palette(float v){return .51+.49*cos(TAU*(v+vec3(.02,.34,.58)));}\nvoid main(){\n vec2 p=(gl_FragCoord.xy-vec2(600.,1000.))/600.;\n float t=sec*.55;\n p-=.13*vec2(sin(t*.87),cos(t*.72));\n float r=max(length(p),.012),a=atan(p.y,p.x)/TAU;\n float z=1./r; float fog=exp(-.105*z);\n vec3 col=vec3(.007,.015,.042)+vec3(.14,.28,.36)*exp(-r*6.);\n for(int j=0;j<12;j++){\n  if(j>=layers)break;\n  float i=float(j),phase=i*2.39996;\n  float depth=z*(1.+.07*i)+t*(2.+.11*i)+phase;\n  float twist=sin(depth*.58+phase+t)*.084+.024*depth;\n  vec2 uv=vec2((a+twist)*12.+i*.5,depth*.8);\n  vec2 q=abs(fract(uv)-.5);\n  float rail=abs(q.x-.32)*2.;\n  float gate=abs(q.y-.4)+max(q.x-.34,0.);\n  float light=.001/(.004+rail*rail*12.)+.002/(.005+gate*gate*24.);\n  float streak=exp(-16.*q.x-4.*q.y)*(.6+.4*cos(phase+depth));\n  col+=fog*palette(.076*depth+i*.113-t*.1)*(light+streak)*(.8/(1.+.18*i));\n }\n col=1.-exp(-col*1.6);\n gl_FragColor=vec4(pow(col,vec3(.8)),1.);\n}\n");CHECK(sv&&sf);
 scene=glCreateProgram();glAttachShader(scene,sv);glAttachShader(scene,sf);glBindAttribLocation(scene,0,"p");glLinkProgram(scene);glGetProgramiv(scene,GL_LINK_STATUS,&ok);CHECK(ok);
 ts=glGetUniformLocation(scene,"sec");ls=glGetUniformLocation(scene,"layers");CHECK(ts>=0&&ls>=0);
 glDisable(GL_DITHER);glViewport(0,0,W,H);glClearColor(0,0,0,1);glClear(GL_COLOR_BUFFER_BIT);CHECK(glGetError()==GL_NO_ERROR);return 0;
}
void yun_rect(int x,int y,int w,int h,uint32_t color){rect(x,y,w,h,95,color);}
void yun_text(int x,int y,const char *s,uint32_t fg,uint32_t bg){
 rect(x,y,20*strlen(s),40,95,bg);for(;*s;s++,x+=20)if(*s!=' ')rect(x,y,20,40,(*s>=32&&*s<=126)?*s-32:31,fg);
}
int yun_scene(float t,int layers){
 glUseProgram(scene);glUniform1f(ts,t);glUniform1i(ls,layers);
 glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,0,tri);glDrawArrays(GL_TRIANGLES,0,3);
 glUseProgram(hud);glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,7*sizeof(float),vertices);
 CHECK(glGetError()==GL_NO_ERROR);return 0;
}
#include <GLES2/gl2ext.h>
static GLuint targets[2],colors[2];
int yun_import(int slot,int fd,int pitch){
 CHECK(slot>=0&&slot<2&&pitch>=4*W);
 EGLDisplay d=eglGetCurrentDisplay();
 PFNEGLCREATEIMAGEKHRPROC create=(PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
 PFNEGLDESTROYIMAGEKHRPROC destroy=(PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
 PFNGLEGLIMAGETARGETRENDERBUFFERSTORAGEOESPROC storage=(PFNGLEGLIMAGETARGETRENDERBUFFERSTORAGEOESPROC)eglGetProcAddress("glEGLImageTargetRenderbufferStorageOES");
 CHECK(create&&destroy&&storage);
 const char *ext=eglQueryString(d,EGL_EXTENSIONS);
 CHECK(ext&&strstr(ext,"EGL_EXT_image_dma_buf_import"));
 EGLint attrs[]={EGL_WIDTH,W,EGL_HEIGHT,H,EGL_LINUX_DRM_FOURCC_EXT,0x34325258,
 EGL_DMA_BUF_PLANE0_FD_EXT,fd,EGL_DMA_BUF_PLANE0_OFFSET_EXT,0,EGL_DMA_BUF_PLANE0_PITCH_EXT,pitch,
 EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT,0,EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT,0,EGL_NONE};
 CHECK(strstr(ext,"EGL_EXT_image_dma_buf_import_modifiers"));
 EGLImageKHR im=create(d,EGL_NO_CONTEXT,EGL_LINUX_DMA_BUF_EXT,NULL,attrs);CHECK(im!=EGL_NO_IMAGE_KHR);
 glGenRenderbuffers(1,&colors[slot]);glBindRenderbuffer(GL_RENDERBUFFER,colors[slot]);storage(GL_RENDERBUFFER,im);destroy(d,im);CHECK(glGetError()==GL_NO_ERROR);
 glGenFramebuffers(1,&targets[slot]);glBindFramebuffer(GL_FRAMEBUFFER,targets[slot]);glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_RENDERBUFFER,colors[slot]);CHECK(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE);return 0;
}
int yun_begin(int slot){CHECK(slot>=0&&slot<2&&targets[slot]);glBindFramebuffer(GL_FRAMEBUFFER,targets[slot]);return glGetError()==GL_NO_ERROR?0:-1;}
int yun_present(void){flush_batch();glFinish();CHECK(glGetError()==GL_NO_ERROR);return 0;}
