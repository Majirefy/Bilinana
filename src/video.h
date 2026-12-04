// video.h —— 内嵌 libmpv（BananaOS：CPU 软解 + OpenGL ES 上屏）
#pragma once

#include <string>

#include "core.h"

struct mpv_handle;
struct mpv_render_context;
class BananaDrm;

namespace duo {

struct VideoPlayer {
  mpv_handle* mpv = nullptr;
  mpv_render_context* rc = nullptr;
  BananaDrm* drm = nullptr;

  double pos = 0;
  double dur = 0;
  double fps = 0;
  double cacheSpeed = 0;
  double cacheDur = 0;
  long long drops = 0;
  double bitrate = 0;
  bool paused = true;
  bool ended = false;
  bool firstFrame = false;
  bool fsReady = false;
  bool subAdded = false;
  std::string pendingAudio;
  std::string pendingSub;
  double pendingSeek = 0;
  bool audioAdded = false;
  bool fileLoaded = false;
  std::string err;

  void setDisplay(BananaDrm* d) { drm = d; }
  bool active() const { return mpv != nullptr; }

  bool start(const fq::Paths& paths, const std::string& videoUrl, const std::string& audioUrl,
             bool hwdec, double startPos, const std::string& subFile, std::string* outErr,
             bool retargetFs = false, int rotate = 0, bool copyHwdec = false, bool lowLatency = false);
  void stop();
  void pause(bool p);
  void seek(double seconds);
  void setVolume(int volume);
  void setSpeed(double speed);
  bool addSubtitle(const std::string& file);
  bool reloadSubtitle();
  void setSubtitleVisible(bool on);
  void osdOverlay(const std::string& ass);
  void showText(const std::string& text);
  void clearOsd();
  void poll();
  void render();
};

}  // namespace duo
