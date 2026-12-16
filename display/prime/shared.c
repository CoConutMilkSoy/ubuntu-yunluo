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
