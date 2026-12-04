#define _GNU_SOURCE
#include <mpv/client.h>
#include <mpv/render.h>
#include <mpv/render_gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <gbm.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <xf86drmMode.h>

static int fd=-1; static uint32_t crtc_id, conn_id; static struct drm_mode_modeinfo mode; static int W=1024,H=768;
static struct gbm_device *gbm; static struct gbm_surface *surf; static struct gbm_bo *bo_prev;
static EGLDisplay dpy; static EGLContext ctx; static EGLSurface es;
static uint32_t fb_prev=0;

static double now(void){struct timespec ts;clock_gettime(CLOCK_MONOTONIC,&ts);return ts.tv_sec+ts.tv_nsec/1e9;}
static int xioctl(int f,unsigned long r,void*a){int n;do n=ioctl(f,r,a);while(n<0&&(errno==EINTR||errno==EAGAIN));return n;}
static void *getproc(void*c,const char*n){(void)c;return(void*)eglGetProcAddress(n);}

static int find_panel(void){
  struct drm_mode_card_res res; uint32_t conns[32]; memset(&res,0,sizeof res);
  if(xioctl(fd,DRM_IOCTL_MODE_GETRESOURCES,&res)<0)return -1;
  if(res.count_connectors>32)res.count_connectors=32;
  res.connector_id_ptr=(uint64_t)(uintptr_t)conns; res.count_fbs=res.count_crtcs=res.count_encoders=0;
  if(xioctl(fd,DRM_IOCTL_MODE_GETRESOURCES,&res)<0)return -1;
  for(uint32_t i=0;i<res.count_connectors;i++){
    struct drm_mode_get_connector c; memset(&c,0,sizeof c); c.connector_id=conns[i];
    if(xioctl(fd,DRM_IOCTL_MODE_GETCONNECTOR,&c)<0)continue;
    if(c.connection!=1||!c.encoder_id||c.connector_type!=DRM_MODE_CONNECTOR_DSI)continue;
    char name[32]; snprintf(name,sizeof name,"DSI-%u",c.connector_type_id);
    if(strcmp(name,"DSI-2"))continue;
    struct drm_mode_get_encoder e; memset(&e,0,sizeof e); e.encoder_id=c.encoder_id;
    if(xioctl(fd,DRM_IOCTL_MODE_GETENCODER,&e)<0||!e.crtc_id)continue;
    struct drm_mode_crtc cr; memset(&cr,0,sizeof cr); cr.crtc_id=e.crtc_id;
    if(xioctl(fd,DRM_IOCTL_MODE_GETCRTC,&cr)<0||!cr.mode_valid)continue;
    crtc_id=e.crtc_id; conn_id=conns[i]; mode=cr.mode; W=mode.hdisplay; H=mode.vdisplay;
    return 0;
  }
  return -1;
}

int main(int argc,char**argv){
  setvbuf(stdout,NULL,_IOLBF,0);
  fd=open("/dev/dri/card0",O_RDWR|O_CLOEXEC); if(fd<0){perror("card0");return 1;}
  if(find_panel()<0){puts("no DSI-2");return 3;}
  printf("panel %ux%u crtc=%u\n",W,H,crtc_id); W=1024; H=768;
  gbm=gbm_create_device(fd); if(!gbm){puts("gbm");return 4;}
  dpy=eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR,gbm,NULL);
  EGLint maj,min; if(!eglInitialize(dpy,&maj,&min)){puts("egl init");return 5;}
  EGLint ca[]={EGL_SURFACE_TYPE,EGL_WINDOW_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES2_BIT,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_NONE};
  EGLConfig cfg; EGLint n=0; if(!eglChooseConfig(dpy,ca,&cfg,1,&n)||!n){puts("cfg");return 6;}
  EGLint xa[]={EGL_CONTEXT_CLIENT_VERSION,2,EGL_NONE};
  ctx=eglCreateContext(dpy,cfg,EGL_NO_CONTEXT,xa); if(ctx==EGL_NO_CONTEXT){puts("ctx");return 7;}
  surf=gbm_surface_create(gbm,W,H,GBM_FORMAT_XRGB8888,GBM_BO_USE_SCANOUT|GBM_BO_USE_RENDERING);
  if(!surf){puts("surf");return 8;}
  es=eglCreateWindowSurface(dpy,cfg,surf,NULL); if(es==EGL_NO_SURFACE){printf("es %x\n",eglGetError());return 9;}
  if(!eglMakeCurrent(dpy,es,es,ctx)){printf("current %x\n",eglGetError());return 10;}
  eglSwapInterval(dpy,0);
  if(xioctl(fd,DRM_IOCTL_SET_MASTER,0)<0){perror("master");return 14;}
  mpv_handle *m=mpv_create(); if(!m)return 11;
  mpv_set_option_string(m,"vo","libmpv"); mpv_set_option_string(m,"ao","null"); mpv_set_option_string(m,"audio","no");
  mpv_set_option_string(m,"hwdec","no"); mpv_set_option_string(m,"terminal","no"); mpv_set_option_string(m,"untimed","yes");
  mpv_set_option_string(m,"cache","no"); mpv_set_option_string(m,"vd-lavc-threads","4");
  int r=mpv_initialize(m); printf("init=%d\n",r); if(r<0)return 12;
  mpv_opengl_init_params ip={getproc,NULL};
  mpv_render_param cp[]={{MPV_RENDER_PARAM_API_TYPE,(void*)MPV_RENDER_API_TYPE_OPENGL},{MPV_RENDER_PARAM_OPENGL_INIT_PARAMS,&ip},{0}};
  mpv_render_context *rc=NULL; r=mpv_render_context_create(&rc,m,cp); printf("rc=%d %s\n",r,mpv_error_string(r)); if(r<0)return 13;
  const char*cmd[]={"loadfile",argv[1],NULL}; mpv_command(m,cmd);
  mpv_opengl_fbo fbo={0,W,H,0}; int flip=1;
  mpv_render_param rp[]={{MPV_RENDER_PARAM_OPENGL_FBO,&fbo},{MPV_RENDER_PARAM_FLIP_Y,&flip},{0}};
  int frames=0; double t0=now(); int first=1;
  for(;;){
    mpv_event*e=mpv_wait_event(m,0.01);
    if(e->event_id==MPV_EVENT_END_FILE){puts("end");break;}
    if(!(mpv_render_context_update(rc)&MPV_RENDER_UPDATE_FRAME))continue;
    if(mpv_render_context_render(rc,rp)<0){puts("render fail");break;}
    mpv_render_context_report_swap(rc);
    if(!eglSwapBuffers(dpy,es)){printf("swap %x\n",eglGetError());break;}
    struct gbm_bo *bo=gbm_surface_lock_front_buffer(surf); if(!bo){puts("lock");break;}
    uint32_t stride=gbm_bo_get_stride(bo); uint32_t handle=gbm_bo_get_handle(bo).u32; uint32_t fb=0;
    if(drmModeAddFB(fd,W,H,24,32,stride,handle,&fb)){perror("addfb");break;}
    if(first){ struct drm_mode_crtc sc; memset(&sc,0,sizeof sc); sc.crtc_id=crtc_id; sc.fb_id=fb; sc.set_connectors_ptr=(uint64_t)(uintptr_t)&conn_id; sc.count_connectors=1; sc.mode=mode; sc.mode_valid=1; if(xioctl(fd,DRM_IOCTL_MODE_SETCRTC,&sc)){perror("setcrtc");break;} first=0; }
    else { struct drm_mode_crtc_page_flip pf; memset(&pf,0,sizeof pf); pf.crtc_id=crtc_id; pf.fb_id=fb; pf.flags=DRM_MODE_PAGE_FLIP_EVENT; if(xioctl(fd,DRM_IOCTL_MODE_PAGE_FLIP,&pf)){perror("flip");break;} struct pollfd p={fd,POLLIN,0}; if(poll(&p,1,100)>0){char ev[512]; if(read(fd,ev,sizeof ev)<=0){} } }
    if(fb_prev){ uint32_t old=fb_prev; xioctl(fd,DRM_IOCTL_MODE_RMFB,&old); }
    fb_prev=fb; if(bo_prev)gbm_surface_release_buffer(surf,bo_prev); bo_prev=bo;
    frames++;
    if(frames==1){printf("first frame %.2f\n",now()-t0);}
  }
  double t=now()-t0; printf("frames=%d elapsed=%.2f fps=%.1f\n",frames,t,frames/t);
  mpv_render_context_free(rc); mpv_terminate_destroy(m);
  eglDestroySurface(dpy,es); gbm_surface_destroy(surf); eglDestroyContext(dpy,ctx); eglTerminate(dpy); gbm_device_destroy(gbm);
  xioctl(fd,DRM_IOCTL_DROP_MASTER,0); close(fd); return 0;
}
