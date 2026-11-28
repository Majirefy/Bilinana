// video.h —— 子进程 mpv（Wayland/GLES + rkmpp-copy）
#pragma once

#include <sys/types.h>

#include <chrono>
#include <string>

#include "core.h"

namespace duo {

struct VideoPlayer {
  pid_t pid = -1;
  int sock = -1;
  std::string sockPath;
  std::string buffer;
  double pos = 0;
  double lastPos = -1;
  double dur = 0;
  bool paused = true;
  bool ended = false;
  double fps = 0;          // mpv estimated-vf-fps
  double cacheSpeed = 0;   // bytes/s
  double cacheDur = 0;     // seconds
  long long drops = 0;     // frame-drop-count
  double bitrate = 0;      // demuxer-bitrate bps
  bool subAdded = false;
  // 弹幕 ASS 是否已经 sub-add
  std::string subPath;
  int screen = 1;  // Weston：0=下屏，1=上屏
  bool dmabufMode = false;
  bool pendingFullscreen = false;  // 不再重设全屏：4K 与 1080P 共用启动时的 output 选择      // dmabuf-wayland 首次全屏可能落在默认屏，需要重设
  bool retargetFs = false;      // 仅 4K dmabuf 需要先普通窗口再全屏到上屏
  int retargetPhase = 0;        // 0 初始，1 等 500ms，2 已退出全屏，3 已重新全屏
  std::chrono::steady_clock::time_point retargetAt;
  std::string err;

  bool active() const { return pid > 0; }
  bool start(const fq::Paths& paths, const std::string& videoUrl, const std::string& audioUrl,
             bool hwdec, double startPos, const std::string& subFile, std::string* outErr,
             bool retargetFs = false, int rotate = 0, bool copyHwdec = false, bool lowLatency = false);
  void stop();
  void pause(bool p);
  void seek(double seconds);
  void setVolume(int volume);
  void setSpeed(double speed);
  // 弹幕：加载 ASS 与显示/隐藏
  bool addSubtitle(const std::string& file);
  bool reloadSubtitle();
  void setSubtitleVisible(bool on);
  // 上屏右上角性能叠加（ASS overlay）
  void osdOverlay(const std::string& ass);
  void showText(const std::string& text);
  void clearOsd();
  void poll();

 private:
  bool send(const std::string& line);
  void parseLines();
};

}  // namespace duo
