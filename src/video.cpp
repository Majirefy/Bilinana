// video.cpp —— 内嵌 libmpv；BananaOS 没有 Wayland 合成器，视频用 OpenGL ES
// render API 画到 EGL/GBM，再由 BananaDrm 翻到上屏。
#include "video.h"

#include <mpv/client.h>
#include <mpv/render.h>
#include <mpv/render_gl.h>

#include <cstdio>
#include <cstring>
#include <unistd.h>
#include <string>

#include "banana_drm.h"
#include "core.h"

namespace duo {
namespace {

void* glProc(void* ctx, const char* name) {
  auto* d = static_cast<BananaDrm*>(ctx);
  return d ? d->getProcAddress(name) : nullptr;
}

void setStr(mpv_handle* m, const char* k, const std::string& v) {
  mpv_set_option_string(m, k, v.c_str());
}
void setPropStr(mpv_handle* m, const char* k, const std::string& v) {
  mpv_set_property_string(m, k, v.c_str());
}
void setPropDouble(mpv_handle* m, const char* k, double v) {
  mpv_set_property(m, k, MPV_FORMAT_DOUBLE, &v);
}

}  // namespace

// Called by BananaDrm::presentVideo before eglSwapBuffers.
int bananaMpvRender(mpv_render_context* rc, int w, int h) {
  mpv_opengl_fbo fbo{0, w, h, 0};
  int flip = 1;
  mpv_render_param rp[] = {
      {MPV_RENDER_PARAM_OPENGL_FBO, &fbo},
      {MPV_RENDER_PARAM_FLIP_Y, &flip},
      {static_cast<mpv_render_param_type>(0), nullptr},
  };
  int r = mpv_render_context_render(rc, rp);
  return r < 0 ? -1 : 0;
}

bool VideoPlayer::start(const fq::Paths& paths, const std::string& videoUrl,
                        const std::string& audioUrl, bool /*hwdec*/, double startPos,
                        const std::string& subFile, std::string* outErr,
                        bool /*retargetFs*/, int rotate, bool /*copyHwdec*/, bool /*lowLatency*/) {
  stop();
  err.clear();
  ended = false;
  paused = false;
  firstFrame = false;
  fsReady = false;
  audioAdded = false;
  fileLoaded = false;
  pendingAudio = audioUrl;
  pendingSub.clear();
  pendingSeek = startPos > 0.2 ? startPos : 0;
  pos = startPos > 0 ? startPos : 0;
  if (!drm) {
    err = "no display";
    if (outErr) *outErr = err;
    return false;
  }
  mpv = mpv_create();
  if (!mpv) {
    err = "mpv_create failed";
    if (outErr) *outErr = err;
    return false;
  }
  setStr(mpv, "vo", "libmpv");
  setStr(mpv, "ao", "alsa");
  setStr(mpv, "hwdec", "no");
  setStr(mpv, "terminal", "no");
  setStr(mpv, "log-file", "/data/bili-test/mpv.log");
  setStr(mpv, "msg-level", "ao=v,ao/alsa=v");
  setStr(mpv, "keepaspect", "yes");
  setStr(mpv, "panscan", "0");
  setStr(mpv, "cache", "yes");
  setStr(mpv, "cache-secs", "30");
  setStr(mpv, "demuxer-max-bytes", "32MiB");
  setStr(mpv, "vd-lavc-threads", "4");
  setStr(mpv, "sub-font-provider", "fontconfig");
  setStr(mpv, "sub-fonts-dir", paths.assets + "/fonts");
  setStr(mpv, "sub-font", "WenQuanYi Micro Hei");
  setStr(mpv, "sub-auto", "no");
  setStr(mpv, "sub-visibility", "yes");
  setStr(mpv, "referrer", "https://www.bilibili.com/");
  setStr(mpv, "user-agent",
         "Mozilla/5.0 (X11; Linux aarch64) AppleWebKit/537.36 Chrome/131.0.0.0 Safari/537.36");
  std::string ca = paths.assets + "/ca.pem";
  if (access(ca.c_str(), R_OK) == 0) setStr(mpv, "tls-ca-file", ca);
  if (rotate != 0) {
    char b[32];
    snprintf(b, sizeof b, "%d", rotate);
    setStr(mpv, "video-rotate", b);
  }
  int r = mpv_initialize(mpv);
  if (r < 0) {
    err = std::string("mpv_initialize: ") + mpv_error_string(r);
    if (outErr) *outErr = err;
    stop();
    return false;
  }
  mpv_opengl_init_params ip{glProc, drm};
  mpv_render_param cp[] = {
      {MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_OPENGL)},
      {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &ip},
      {static_cast<mpv_render_param_type>(0), nullptr},
  };
  r = mpv_render_context_create(&rc, mpv, cp);
  if (r < 0) {
    err = std::string("render_context: ") + mpv_error_string(r);
    if (outErr) *outErr = err;
    stop();
    return false;
  }
  const char* props[] = {"time-pos",   "duration",  "pause",      "cache-speed",
                         "demuxer-cache-duration", "frame-drop-count", "estimated-vf-fps",
                         "demuxer-bitrate"};
  for (int i = 0; i < 8; ++i) mpv_observe_property(mpv, i + 1, props[i], MPV_FORMAT_DOUBLE);
  const char* cmd[] = {"loadfile", videoUrl.c_str(), nullptr};
  r = mpv_command(mpv, cmd);
  if (r < 0) {
    err = std::string("loadfile: ") + mpv_error_string(r);
    if (outErr) *outErr = err;
    stop();
    return false;
  }
  // Bilibili DASH audio is a separate .m4s; wait for MPV_EVENT_FILE_LOADED in
  // poll() before audio-add. mpv rejects the command while loadfile is in flight
  // (this was the "some videos are silent" race).
  if (!subFile.empty()) pendingSub = subFile;
  fsReady = true;
  drm->setVideoActive(true);
  mpv_set_property_string(mpv, "pause", "no");
  fq::logInfo("libmpv start url=%s audio=%d ca=%d", videoUrl.c_str(), !audioUrl.empty(),
              access(ca.c_str(), R_OK) == 0);
  return true;
}

void VideoPlayer::stop() {
  if (rc) {
    mpv_render_context_free(rc);
    rc = nullptr;
  }
  if (mpv) {
    mpv_terminate_destroy(mpv);
    mpv = nullptr;
  }
  paused = true;
  firstFrame = false;
  fsReady = false;
  audioAdded = false;
  fileLoaded = false;
  pendingAudio.clear();
  pendingSub.clear();
  pendingSeek = 0;
  if (drm) drm->setVideoActive(false);
}

void VideoPlayer::pause(bool p) {
  if (!mpv) return;
  mpv_set_property_string(mpv, "pause", p ? "yes" : "no");
  paused = p;
}

void VideoPlayer::seek(double seconds) {
  if (!mpv) return;
  if (seconds < 0) seconds = 0;
  char buf[32];
  snprintf(buf, sizeof buf, "%.3f", seconds);
  const char* cmd[] = {"seek", buf, "absolute", "exact", nullptr};
  mpv_command(mpv, cmd);
  pos = seconds;
}

void VideoPlayer::setVolume(int volume) {
  if (mpv) setPropDouble(mpv, "volume", volume);
}

void VideoPlayer::setSpeed(double speed) {
  if (mpv) setPropDouble(mpv, "speed", speed);
}

bool VideoPlayer::addSubtitle(const std::string& file) {
  if (!mpv) return false;
  if (!fileLoaded) { pendingSub = file; return true; }
  const char* cmd[] = {"sub-add", file.c_str(), "select", nullptr};
  int r = mpv_command(mpv, cmd);
  if (r < 0) {
    fq::logWarn("sub-add %s: %s", file.c_str(), mpv_error_string(r));
    return false;
  }
  subAdded = true;
  fq::logInfo("sub-add %s ok", file.c_str());
  return true;
}

bool VideoPlayer::reloadSubtitle() {
  if (!mpv) return false;
  mpv_command_string(mpv, "sub-reload");
  return true;
}

void VideoPlayer::setSubtitleVisible(bool on) {
  if (mpv) mpv_set_property_string(mpv, "sub-visibility", on ? "yes" : "no");
}
void VideoPlayer::osdOverlay(const std::string&) {}

void VideoPlayer::showText(const std::string&) {
  // OSD text would go through libass; the current BananaOS bundle stubs libass.
}

void VideoPlayer::clearOsd() {}

void VideoPlayer::poll() {
  if (!mpv) return;
  while (true) {
    mpv_event* e = mpv_wait_event(mpv, 0);
    if (!e || e->event_id == MPV_EVENT_NONE) break;
    if (e->event_id == MPV_EVENT_END_FILE) {
      ended = true;
      break;
    }
    if (e->event_id == MPV_EVENT_FILE_LOADED) {
      fileLoaded = true;
      if (!audioAdded && !pendingAudio.empty()) {
        const char* add[] = {"audio-add", pendingAudio.c_str(), "select", nullptr};
        int ar = mpv_command(mpv, add);
        fq::logInfo("libmpv audio-add=%d (%s)", ar, ar < 0 ? mpv_error_string(ar) : "ok");
        if (ar >= 0) audioAdded = true;
      }
      if (!pendingSub.empty()) {
        std::string f = pendingSub;
        pendingSub.clear();
        addSubtitle(f);
      }
      if (pendingSeek > 0.2) {
        char buf[32];
        snprintf(buf, sizeof buf, "%.3f", pendingSeek);
        const char* seek[] = {"seek", buf, "absolute", "exact", nullptr};
        int sr = mpv_command(mpv, seek);
        fq::logInfo("libmpv seek %.1f -> %d", pendingSeek, sr);
        pendingSeek = 0;
      }
      continue;
    }
    if (e->event_id != MPV_EVENT_PROPERTY_CHANGE || !e->data) continue;
    auto* p = static_cast<mpv_event_property*>(e->data);
    if (p->format != MPV_FORMAT_DOUBLE || !p->data) continue;
    double v = *static_cast<double*>(p->data);
    std::string n = p->name ? p->name : "";
    if (n == "time-pos") pos = v;
    else if (n == "duration") dur = v;
    else if (n == "pause") paused = v > 0.5;
    else if (n == "cache-speed") cacheSpeed = v;
    else if (n == "demuxer-cache-duration") cacheDur = v;
    else if (n == "frame-drop-count") drops = (long long)v;
    else if (n == "estimated-vf-fps") fps = v;
    else if (n == "demuxer-bitrate") bitrate = v;
  }
}

void VideoPlayer::render() {
  if (!rc || !drm) return;
  uint64_t flags = mpv_render_context_update(rc);
  if (!(flags & MPV_RENDER_UPDATE_FRAME)) return;
  if (!drm->presentVideo(rc)) return;
  mpv_render_context_report_swap(rc);
  firstFrame = true;
}

}  // namespace duo
