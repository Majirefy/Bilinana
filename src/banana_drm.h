// BananaOS dual-panel DRM/KMS display: dumb buffers for the UI, EGL/GBM for video.
#pragma once
#include <cstdint>
struct mpv_render_context;

class BananaDrm {
 public:
  BananaDrm();
  ~BananaDrm();
  bool init(int panelW, int panelH);
  void shutdown();
  bool ok() const { return fd_ >= 0; }

  // pixels: whole 1024x1536 canvas (top half then bottom half), XRGB/ARGB 32bpp
  bool presentUI(const void* pixels, int pitch, int w, int h, bool includeTop);
  bool presentVideo(mpv_render_context* rc);
  // Experimental Phase 0: draw a test pattern on the bottom panel through EGL/GBM.
  bool probeBottomGL(int seconds);
  void setVideoActive(bool on) { videoActive_ = on; }
  bool videoActive() const { return videoActive_; }

  void* getProcAddress(const char* name);

 private:
  struct Panel {
    uint32_t conn = 0, crtc = 0, w = 0, h = 0;
    struct { uint32_t handle, fb, pitch; uint64_t size; uint8_t* map; } buf[2];
    int front = 0;
    bool first = true;
  };
  bool findPanels(int w, int h);
  bool makeBuffers(Panel& p);
  bool setMode(Panel& p, int idx);
  bool flip(Panel& p, uint32_t fb);
  bool waitFlip();
  void freeDumb(Panel& p);
  bool initEgl();
  bool initEglBottom();

  int fd_ = -1;
  Panel top_, bottom_;
  bool videoActive_ = false;
  bool topIsVideo_ = false;
  void* gbm_ = nullptr;
  void* gbmSurf_ = nullptr;
  void* gbmSurfBottom_ = nullptr;
  void* eglDpy_ = nullptr;
  void* eglCtx_ = nullptr;
  void* eglCtxBottom_ = nullptr;
  void* eglSurf_ = nullptr;
  void* eglSurfBottom_ = nullptr;
  void* boPrev_ = nullptr;
  uint32_t fbPrev_ = 0;
};
