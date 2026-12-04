#include <mpv/client.h>
#include <mpv/render.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
static double now(void){ struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts); return ts.tv_sec+ts.tv_nsec/1e9; }
int main(int argc,char**argv){
  int W=1024,H=768;
  mpv_handle *m=mpv_create(); if(!m)return 1;
  mpv_set_option_string(m,"vo","libmpv");
  mpv_set_option_string(m,"ao","null");
  mpv_set_option_string(m,"audio","no");
  mpv_set_option_string(m,"hwdec","no");
  mpv_set_option_string(m,"terminal","no");
  mpv_set_option_string(m,"untimed","yes");
  mpv_set_option_string(m,"cache","no");
  mpv_set_option_string(m,"vd-lavc-threads","4");
  int r=mpv_initialize(m); printf("init=%d %s\n",r,mpv_error_string(r)); if(r<0)return 2;
  mpv_render_param cp[]={ {MPV_RENDER_PARAM_API_TYPE,(void*)MPV_RENDER_API_TYPE_SW}, {0} };
  mpv_render_context *ctx=NULL;
  r=mpv_render_context_create(&ctx,m,cp); printf("render_ctx=%d %s\n",r,mpv_error_string(r)); if(r<0)return 3;
  const char *cmd[]={"loadfile",argv[1],NULL}; mpv_command(m,cmd);
  size_t stride=4096; void *buf=NULL; if(posix_memalign(&buf,64,stride*H))return 4; memset(buf,0,stride*H);
  int size[2]={W,H}; char fmt[]="rgb0"; int frames=0; double t0=now(),t1=0;
  for(;;){
    mpv_event *e=mpv_wait_event(m,0.02);
    if(e->event_id==MPV_EVENT_END_FILE){ printf("end\n"); break; }
    if(e->event_id==MPV_EVENT_FILE_LOADED) t1=now();
    uint64_t flags=mpv_render_context_update(ctx);
    if(flags & MPV_RENDER_UPDATE_FRAME){
      mpv_render_param rp[]={
        {MPV_RENDER_PARAM_SW_SIZE,size},
        {MPV_RENDER_PARAM_SW_FORMAT,fmt},
        {MPV_RENDER_PARAM_SW_STRIDE,&stride},
        {MPV_RENDER_PARAM_SW_POINTER,buf},
        {0}
      };
      r=mpv_render_context_render(ctx,rp);
      if(r<0){printf("render err %s\n",mpv_error_string(r));break;}
      mpv_render_context_report_swap(ctx);
      frames++;
    }
  }
  double t=now()-t0;
  printf("frames=%d elapsed=%.2fs fps=%.1f file_loaded_offset=%.2f\n",frames,t,frames/t,t1-t0);
  FILE*f=fopen("/data/bili-test/sw.ppm","wb"); if(f){fprintf(f,"P6\n%d %d\n255\n",W,H); unsigned char*p=buf; for(int y=0;y<H;y++)for(int x=0;x<W;x++){fputc(p[y*stride+x*4+0],f);fputc(p[y*stride+x*4+1],f);fputc(p[y*stride+x*4+2],f);} fclose(f);}
  mpv_render_context_free(ctx); mpv_terminate_destroy(m); return 0;
}
