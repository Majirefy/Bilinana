// BananaOS dual-panel DRM/KMS display: dumb buffers for the UI, EGL/GBM for video.
#pragma once
#include <cstdint>
struct mpv_render_context;
namespace duo { struct GlesLayer; }

class BananaDrm {
 public:
  BananaDrm();
  ~BananaDrm();
  bool init(int panelW, int panelH);
  void shutdown();
  bool ok() const { return fd_ >= 0; }
  // Detected physical panel mode from DRM/KMS (0 before init()).
  int panelWidth() const { return (int)top_.w; }
  int panelHeight() const { return (int)top_.h; }

  // pixels: whole 1024x1536 canvas (top half then bottom half), XRGB/ARGB 32bpp
  bool presentUI(const void* pixels, int pitch, int w, int h, bool includeTop,
                 bool includeBottom = true, bool wait = true);
  bool presentVideo(mpv_render_context* rc);
  // Experimental Phase 0: draw a test pattern on the bottom panel through EGL/GBM.
  bool probeBottomGL(int seconds);
  // Experimental Phase 2: compose chrome + card layers on the bottom GPU.
  bool presentBottomGles(const duo::GlesLayer& chrome, const duo::GlesLayer& cards,
                         int cardsX, int cardsY, int cardsW, int cardsH, int scrollY,
                         bool wait = true, const duo::GlesLayer* overlay = nullptr);
  bool presentTopGles(const duo::GlesLayer& top, bool wait = true);
  bool waitFlips(int count);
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
  bool flip(Panel& p, uint32_t fb, bool wait = true);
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
  uint32_t fbBottomPrev_ = 0;
  void* boBottomPrev_ = nullptr;
  unsigned glProgram_ = 0;
  unsigned glTex_[3] = {0, 0, 0};
  uint64_t glTexVersion_[3] = {0, 0, 0};
  bool glBottomReady_ = false;
  unsigned glTopProgram_ = 0;
  unsigned glTopTex_ = 0;
  uint64_t glTopTexVersion_ = 0;
  bool glTopReady_ = false;
  uint32_t fbTopGlesPrev_ = 0;
  void* boTopGlesPrev_ = nullptr;
};
