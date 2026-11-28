// video.cpp —— 子进程 mpv + JSON IPC
//
// 上屏是独立 Wayland 客户端窗口（--fs --fs-screen），下屏仍是本程序的
// wl_shm 窗口。这样不用把 libmpv 的 OpenGL 上下文和软件画布混在一起，
// 也直接复用了已经验证过的 rkmpp-copy 构建。
#include "video.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <poll.h>
#include <cerrno>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#include <sys/resource.h>

#include <cstdlib>
#include <vector>

namespace duo {
using namespace fq;

namespace {

std::string jsonEscape(const std::string& s) {
  std::string o;
  for (char c : s) {
    if (c == '"' || c == '\\') o.push_back('\\');
    if (c == '\n') { o += "\\n"; continue; }
    if (c == '\r') continue;
    if (c == '\t') { o += "\\t"; continue; }
    o.push_back(c);
  }
  return o;
}

int connectUnix(const std::string& path) {
  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0) return -1;
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  if (path.size() >= sizeof(addr.sun_path)) {
    close(fd);
    return -1;
  }
  strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
  if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
    close(fd);
    return -1;
  }
  int flags = fcntl(fd, F_GETFL, 0);
  fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  return fd;
}

bool fileExists(const std::string& p) {
  struct stat st;
  return stat(p.c_str(), &st) == 0;
}

}  // namespace

bool VideoPlayer::send(const std::string& line) {
  if (sock < 0) return false;
  std::string msg = line + "\n";
  size_t off = 0;
  while (off < msg.size()) {
    ssize_t n = write(sock, msg.data() + off, msg.size() - off);
    if (n > 0) {
      off += static_cast<size_t>(n);
      continue;
    }
    if (n < 0 && (errno == EINTR)) continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      struct pollfd pfd{sock, POLLOUT, 0};
      ::poll(&pfd, 1, 100);
      continue;
    }
    return false;
  }
  return true;
}

bool VideoPlayer::start(const Paths& paths, const std::string& videoUrl,
                        const std::string& audioUrl, bool hwdec, double startPos,
                        const std::string& subFile, std::string* outErr, bool retargetFs,
                        int rotate, bool copyHwdec, bool lowLatency) {
  stop();
  ended = false;
  paused = false;
  fps = 0;
  subAdded = false;
  subPath = subFile;
  pos = startPos > 0 ? startPos : 0;
  lastPos = -1;
  dur = 0;
  err.clear();
  dmabufMode = false;  // 4K 已改为 idle->全屏->loadfile，不再用定时 retarget
  this->retargetFs = retargetFs;
  retargetPhase = 0;

  std::string bin = paths.root + "/mpv/bin/mpv";
  std::string libdir = paths.root + "/mpv/lib";
  if (!fileExists(bin)) {
    // 开发机/设备上的调试包
    bin = "/tmp/rkmpp4/bin/mpv";
    libdir = "/tmp/rkmpp4/lib";
  }
  if (!fileExists(bin)) {
    err = "找不到 mpv 播放器（包内 mpv/bin/mpv）";
    if (outErr) *outErr = err;
    return false;
  }

  char tmpl[] = "/tmp/bilirg-mpv-XXXXXX";
  int fd = mkstemp(tmpl);
  if (fd < 0) {
    err = "mkstemp 失败";
    if (outErr) *outErr = err;
    return false;
  }
  close(fd);
  unlink(tmpl);
  sockPath = std::string(tmpl) + ".sock";

  std::vector<std::string> args;
  args.push_back(bin);
  args.push_back("--no-config");
  args.push_back("--input-ipc-server=" + sockPath);
  // 点播仍先窗口加载再全屏，避开输出枚举竞态；直播直接全屏，
  // 因为 dmabuf-wayland 在窗口模式下不会合成（黑屏、0 帧）。
  const bool window4k = !lowLatency;
  if (hwdec && !copyHwdec) {
    // rkmpp 解码帧直接经 zwp_linux_dmabuf_v1 交给 Weston，不再回拷到系统内存。
    args.push_back("--vo=dmabuf-wayland");
    args.push_back("--hwdec=rkmpp");
  } else if (copyHwdec) {
    args.push_back("--vo=gpu");
    args.push_back("--gpu-context=wayland");
    args.push_back("--opengl-es=yes");
    args.push_back("--hwdec=rkmpp-copy");
  } else {
    args.push_back("--vo=gpu");
    args.push_back("--gpu-context=wayland");
    args.push_back("--opengl-es=yes");
    args.push_back("--hwdec=no");
  }
  args.push_back("--ao=pulse,alsa");
  // dmabuf-wayland 首次 map 时可能把窗口放到底屏（Weston 默认输出），
  // 先以非全屏创建，等窗口映射完成后再显式全屏到目标 output。
  if (window4k) {
    // 直接带 URL 启动（不再 loadfile），先窗口加载；收到 file-loaded
    // 事件后再指定 DSI-1 全屏。此时输出已枚举完，不会落错屏。
    args.push_back("--fs=no");
    args.push_back("--force-window=yes");
    args.push_back("--geometry=1024x768+0+0");
    args.push_back("--border=no");
    pendingFullscreen = false;  // 等真正的 file-loaded 事件
  } else {
    args.push_back("--fs");
    // 只按 output 名指定上屏；不再同时给枚举序号，避免名字未命中时序号回退到下屏。
    args.push_back("--fs-screen-name=DSI-1");
  }
  if (rotate != 0) args.push_back("--video-rotate=" + std::to_string(rotate));
  args.push_back("--osd-level=1");
  args.push_back("--no-input-default-bindings");
  args.push_back("--really-quiet");
  args.push_back("--keep-open=no");
  args.push_back("--cache=yes");
  if (lowLatency) {
    // 直播从最新分片开始，避免默认落后 3 个 HLS 分片才出画。
    args.push_back("--cache-secs=3");
    args.push_back("--demuxer-max-bytes=16MiB");
    args.push_back("--demuxer-readahead-secs=1");
    args.push_back("--demuxer-lavf-o=live_start_index=-1");
  } else {
    args.push_back("--demuxer-max-bytes=32MiB");
    args.push_back("--cache-secs=30");
  }
  args.push_back("--referrer=https://www.bilibili.com/");
  args.push_back("--user-agent=Mozilla/5.0 (X11; Linux aarch64) AppleWebKit/537.36 Chrome/131.0.0.0 Safari/537.36");
  if (startPos > 0.2) args.push_back("--start=" + std::to_string(static_cast<int>(startPos)));
  if (!audioUrl.empty()) args.push_back("--audio-file=" + audioUrl);
  if (!subFile.empty()) args.push_back("--sub-file=" + subFile);
  args.push_back(videoUrl);

  pid = fork();
  if (pid < 0) {
    err = "fork 失败";
    if (outErr) *outErr = err;
    return false;
  }
  if (pid == 0) {
    setpriority(PRIO_PROCESS, 0, 0);
    setenv("LD_LIBRARY_PATH", libdir.c_str(), 1);
    setenv("HOME", "/tmp", 1);
    setenv("XDG_RUNTIME_DIR", "/var/run", 1);
    setenv("WAYLAND_DISPLAY", "wayland-0", 1);
    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (auto& s : args) argv.push_back(const_cast<char*>(s.c_str()));
    argv.push_back(nullptr);
    execv(bin.c_str(), argv.data());
    _exit(127);
  }

  for (int i = 0; i < 60; ++i) {
    sock = connectUnix(sockPath);
    if (sock >= 0) break;
    usleep(50000);
    int status = 0;
    if (waitpid(pid, &status, WNOHANG) == pid) {
      pid = -1;
      err = "mpv 启动失败（退出码 " + std::to_string(WEXITSTATUS(status)) + "）";
      if (outErr) *outErr = err;
      return false;
    }
  }
  if (sock < 0) {
    err = "mpv IPC 连接超时";
    if (outErr) *outErr = err;
    stop();
    return false;
  }
  send(R"({"command":["observe_property",1,"time-pos"]})");
  send(R"({"command":["observe_property",2,"duration"]})");
  send(R"({"command":["observe_property",3,"pause"]})");
  send(R"({"command":["observe_property",4,"eof-reached"]})");
  send(R"({"command":["observe_property",5,"estimated-vf-fps"]})");
  send(R"({"command":["observe_property",6,"cache-speed"]})");
  send(R"({"command":["observe_property",7,"frame-drop-count"]})");
  send(R"({"command":["observe_property",8,"demuxer-cache-duration"]})");
  send(R"({"command":["observe_property",9,"demuxer-bitrate"]})");
  if (!subFile.empty()) subAdded = true;
  return true;
}

void VideoPlayer::stop() {
  if (sock >= 0) {
    send(R"({"command":["quit"]})");
    close(sock);
    sock = -1;
  }
  if (pid > 0) {
    for (int i = 0; i < 10; ++i) {
      int status = 0;
      pid_t r = waitpid(pid, &status, WNOHANG);
      if (r == pid) {
        pid = -1;
        break;
      }
      usleep(50000);
    }
    if (pid > 0) {
      kill(pid, SIGTERM);
      usleep(100000);
      kill(pid, SIGKILL);
      waitpid(pid, nullptr, 0);
      pid = -1;
    }
  }
  if (!sockPath.empty()) {
    unlink(sockPath.c_str());
    sockPath.clear();
  }
  buffer.clear();
}

void VideoPlayer::pause(bool p) {
  paused = p;
  send(std::string(R"({"command":["set_property","pause",)") + (p ? "true" : "false") + "]}");
}

void VideoPlayer::seek(double seconds) {
  if (seconds < 0) seconds = 0;
  if (dur > 0 && seconds > dur) seconds = dur;
  pos = seconds;
  char buf[128];
  snprintf(buf, sizeof(buf), R"({"command":["seek",%.3f,"absolute"]})", seconds);
  send(buf);
}

void VideoPlayer::setVolume(int volume) {
  if (volume < 0) volume = 0;
  if (volume > 100) volume = 100;
  send(R"({"command":["set_property","volume",)" + std::to_string(volume) + "]}");
}

void VideoPlayer::setSpeed(double speed) {
  if (speed < 0.25) speed = 0.25;
  if (speed > 4.0) speed = 4.0;
  char buf[128];
  snprintf(buf, sizeof(buf), R"({"command":["set_property","speed",%.3f]})", speed);
  send(buf);
}

bool VideoPlayer::reloadSubtitle() {
  if (sock < 0) return false;
  return send(R"({"command":["sub-reload"]})");
}

bool VideoPlayer::addSubtitle(const std::string& file) {
  if (file.empty()) return false;
  subPath = file;
  std::string cmd = R"({"command":["sub-add",")" + jsonEscape(file) + R"(","select"]})";
  subAdded = send(cmd);
  return subAdded;
}

void VideoPlayer::setSubtitleVisible(bool on) {
  send(std::string(R"({"command":["set_property","sub-visibility",)") + (on ? "true" : "false") + "]}");
}

void VideoPlayer::osdOverlay(const std::string& ass) {
  std::string cmd = R"({"command":["osd-overlay","duo-stats","ass-events",")" +
                    jsonEscape(ass) + R"(",1920,1080,0]})";
  send(cmd);
}

void VideoPlayer::showText(const std::string& text) {
  send(R"({"command":["set_property","osd-align-x","right"]})");
  send(R"({"command":["set_property","osd-align-y","top"]})");
  send(R"({"command":["set_property","osd-margin-x",30]})");
  send(R"({"command":["set_property","osd-margin-y",20]})");
  send(std::string("{\"command\":[\"show-text\",\"") + jsonEscape(text) + "\",1500]}");
}

void VideoPlayer::clearOsd() {
  send(R"({"command":["osd-overlay","duo-stats","none","",0,0,0]})");
}

void VideoPlayer::poll() {
  // mpv 在 eof 后会自动退出；及时回收，避免 active() 仍为 true 导致 A 键只触发 pause
  if (pid > 0) {
    int status = 0;
    if (waitpid(pid, &status, WNOHANG) == pid) {
      pid = -1;
      // mpv 自然播完会直接退出；补一个 ended，避免 UI 永远停在“播放中”
      if (!ended) {
        ended = true;
        paused = true;
        if (dur > 0) pos = dur;
      }
      if (sock >= 0) {
        close(sock);
        sock = -1;
      }
    }
  }
  // dmabuf-wayland 启动时可能还没枚举到第二块屏，--fs-screen=1 会回退到屏 0（下屏）。
  // 等窗口/输出就绪后重新全屏一次，让 Weston 按 --fs-screen=1 放回上屏。
  if (dmabufMode && pid > 0) {
    auto now = std::chrono::steady_clock::now();
    if (retargetPhase == 0) {
      retargetAt = now;
      retargetPhase = 1;
    } else if (retargetPhase == 1 &&
               std::chrono::duration_cast<std::chrono::milliseconds>(now - retargetAt).count() > 500) {
      send(R"({"command":["set_property","fullscreen",false]})");
      retargetAt = now;
      retargetPhase = 2;
      logInfo("mpv retarget: leave fullscreen before screen=%d", screen);
    } else if (retargetPhase == 2 &&
               std::chrono::duration_cast<std::chrono::milliseconds>(now - retargetAt).count() > 120) {
      send(R"({"command":["set_property","fs-screen-name","DSI-1"]})");
      send(R"({"command":["set_property","fs-screen",1]})");
      send(R"({"command":["set_property","fullscreen",true]})");
      retargetPhase = 3;
      logInfo("mpv retarget: fullscreen again screen=%d", screen);
    }
  }
  // 读取 mpv 的 observe 事件；socket 是 O_NONBLOCK，读到 EAGAIN 为止。
  if (sock >= 0) {
    char tmp[8192];
    while (true) {
      ssize_t n = read(sock, tmp, sizeof(tmp));
      if (n > 0) {
        buffer.append(tmp, static_cast<size_t>(n));
        if (buffer.size() > (1u << 20)) buffer.erase(0, buffer.size() - (1u << 20));
      } else {
        break;
      }
    }
  }
  parseLines();
  if (pendingFullscreen && pid > 0) {
    pendingFullscreen = false;
    send(R"({"command":["set_property","fs-screen-name","DSI-1"]})");
    send(R"({"command":["set_property","fs-screen",1]})");
    send(R"({"command":["set_property","fullscreen",true]})");
    logInfo("mpv file-loaded: fullscreen on DSI-1");
  }
  lastPos = pos;
}

void VideoPlayer::parseLines() {
  size_t start = 0;
  while (true) {
    size_t nl = buffer.find('\n', start);
    if (nl == std::string::npos) break;
    std::string line = buffer.substr(start, nl - start);
    start = nl + 1;
    auto numAfter = [&](const char* name, double& out) {
      std::string key = std::string("\"name\":\"") + name + "\"";
      if (line.find(key) == std::string::npos) return false;
      size_t p = line.find("\"data\":", line.find(key));
      if (p == std::string::npos) return false;
      p += 7;
      while (p < line.size() && (line[p] == ' ')) ++p;
      if (p >= line.size() || line[p] == 'n') return false;
      out = atof(line.c_str() + p);
      return true;
    };
    numAfter("time-pos", pos);
    numAfter("duration", dur);
    numAfter("estimated-vf-fps", fps);
    numAfter("cache-speed", cacheSpeed);
    numAfter("demuxer-cache-duration", cacheDur);
    numAfter("demuxer-bitrate", bitrate);
    double d = 0; if (numAfter("frame-drop-count", d)) drops = (long long)d;
    if (line.find("\"event\":\"file-loaded\"") != std::string::npos) {
      pendingFullscreen = true;
    }
    if (line.find("\"name\":\"eof-reached\"") != std::string::npos) {
      if (line.find("\"data\":true") != std::string::npos) {
        ended = true;
        paused = true;
        if (dur > 0) pos = dur;
      }
    }
  }
  if (start > 0) buffer.erase(0, start);
}

}  // namespace duo
