#include "platform.h"
#include "gles_layer.h"

#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <sstream>

namespace fq {

const char* btnName(Btn b) {
  switch (b) {
    case Btn::Up: return "Up";
    case Btn::Down: return "Down";
    case Btn::Left: return "Left";
    case Btn::Right: return "Right";
    case Btn::A: return "A";
    case Btn::B: return "B";
    case Btn::X: return "X";
    case Btn::Y: return "Y";
    case Btn::L1: return "L1";
    case Btn::L2: return "L2";
    case Btn::R1: return "R1";
    case Btn::R2: return "R2";
    case Btn::Start: return "Start";
    case Btn::Select: return "Select";
    case Btn::Menu: return "Menu";
    case Btn::VolUp: return "VolUp";
    case Btn::VolDown: return "VolDown";
    case Btn::Power: return "Power";
    case Btn::Quit: return "Quit";
    default: return "?";
  }
}

namespace {

std::string readFileTrim(const std::string& path) {
  std::ifstream f(path);
  if (!f) return "";
  std::string s;
  std::getline(f, s);
  return trim(s);
}

// 归一化：小写 + 只留字母数字
std::string normalizeModel(const std::string& s) {
  std::string o;
  for (char c : s) {
    if (c >= 'A' && c <= 'Z') {
      o.push_back(static_cast<char>(c - 'A' + 'a'));
    } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
      o.push_back(c);
    }
  }
  return o;
}

std::string readBoardIniModel() {
  const char* paths[] = {"/oem/board.ini", "/mnt/vendor/oem/board.ini"};
  for (const char* p : paths) {
    std::ifstream f(p);
    if (!f) continue;
    std::string line;
    while (std::getline(f, line)) {
      line = trim(line);
      if (line.empty() || line[0] == '#') continue;
      size_t eq = line.find('=');
      if (eq == std::string::npos) continue;
      std::string k = lowerAscii(trim(line.substr(0, eq)));
      std::string v = trim(line.substr(eq + 1));
      if (!v.empty() && (v.front() == '"' || v.front() == '\'')) v = v.substr(1);
      if (!v.empty() && (v.back() == '"' || v.back() == '\'')) v.pop_back();
      if (k == "model" || k == "board" || k == "device_model" || k == "machine") {
        if (!v.empty()) return v;
      }
    }
  }
  return "";
}

std::string executableStem() {
  char buf[4096];
  ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
  if (n <= 0) return "";
  std::string exe(buf, static_cast<size_t>(n));
  size_t slash = exe.find_last_of('/');
  std::string base = (slash == std::string::npos) ? exe : exe.substr(slash + 1);
  size_t dot = base.find_last_of('.');
  if (dot != std::string::npos && dot > 0) base = base.substr(0, dot);
  return base;
}

struct ModelRule {
  const char* needle;   // 归一化后的机型关键字（长别名优先）
  int panelW;
  int panelH;
  const char* name;
};

// panelW/panelH are the PHYSICAL panel modes: RG DS Plus is 1024x768, RG DS
// is 640x480. The UI always draws into the logical 1024x768-per-panel canvas
// and is scaled to the physical panel when presented.
const ModelRule kRules[] = {
    {"rgdsplus", 1024, 768, "RG DS Plus"},
    {"rgds", 640, 480, "RG DS"},
    {"rg34xxsp", 720, 480, "RG34XX SP"},
    {"rg34xx", 720, 480, "RG34XX"},
    {"rg35xx", 640, 480, "RG35XX"},
    {"rg40xx", 640, 480, "RG40XX"},
    {"rg28xx", 640, 480, "RG28XX"},
    {"rgcubexx", 720, 480, "RG CubeXX"},
};

}  // namespace

ScreenInfo detectScreen() {
  ScreenInfo s;
  std::string model;
  if (const char* env = getenv("APP_DEVICE_MODEL")) model = env;
  if (model.empty()) model = readBoardIniModel();
  if (model.empty()) model = readFileTrim("/proc/device-tree/model");
  if (model.empty()) model = executableStem();

  std::string norm = normalizeModel(model);
  s.model = model.empty() ? "unknown" : model;
  s.profileName = "default";
  s.panelW = 1024;
  s.panelH = 768;
  for (const auto& r : kRules) {
    if (norm.find(r.needle) != std::string::npos) {
      s.panelW = r.panelW;
      s.panelH = r.panelH;
      s.profileName = r.name;
      break;
    }
  }
  // 允许显式覆盖（调试 / 出图）
  if (const char* w = getenv("BILIMUSIC_PANEL_W")) s.panelW = atoi(w);
  if (const char* h = getenv("BILIMUSIC_PANEL_H")) s.panelH = atoi(h);

  // The logical canvas is always 1024x768 per panel (1024x1536 stacked), even
  // on RG DS where the physical panels are 640x480. The presenters scale the
  // logical canvas onto the detected panel mode (5/8 on RG DS).
  s.canvasW = 1024;
  s.canvasH = 1536;
  // 默认竖版单窗口：1024×1536，画布原样贴上，上屏=上半、下屏=下半。
  // （横版 2048×768 用 BILIMUSIC_WINDOW_HORIZONTAL=1 切回去）
  const char* horiz = getenv("BILIMUSIC_WINDOW_HORIZONTAL");
  const bool horizontal = horiz && horiz[0] == '1';
  if (horizontal) {
    s.windowW = s.canvasW * 2;
    s.windowH = s.canvasH / 2;
  } else {
    s.windowW = s.canvasW;
    s.windowH = s.canvasH;
  }
  if (const char* ow = getenv("BILIMUSIC_WINDOW_W")) s.windowW = atoi(ow);
  if (const char* oh = getenv("BILIMUSIC_WINDOW_H")) s.windowH = atoi(oh);
  s.portrait = true;
  return s;
}

// ================================================================ Platform
Platform::Platform() = default;
Platform::~Platform() { shutdown(); }

bool Platform::init(const std::string& appName, const ScreenInfo& screen) {
  screen_ = screen;
#ifdef BANANA
  // BananaOS has no compositor. Its patched SDL2 dummy driver puts one
  // 1024x1536 window on both DSI panels (SDL_BANANA_PANELS=stack).
  // BILIRGDS_NO_PANELS=1: plain dummy driver (headless --shot over SSH).
  const bool noPanels = getenv("BILIRGDS_NO_PANELS") != nullptr;
  headless_ = noPanels;
  setenv("SDL_VIDEODRIVER", "dummy", 1);
  unsetenv("SDL_BANANA_PANELS");
  // Display is owned by BananaDrm (DRM/KMS), not SDL: SDL only draws into memory.
#else
  const char* vd = SDL_getenv("SDL_VIDEODRIVER");
  headless_ = (vd && std::string(vd) == "dummy");

  // 有合成器但没显式指定驱动时，走“SDL 离屏渲染 + 自己用 wl_shm 贴屏”。
  // 这样不依赖 EGL/GLES，也就绕开了 SDL wayland 后端 software renderer 的崩溃路径。
  const bool vdOffscreen = vd && std::string(vd) == "offscreen";
  const bool vdWayland = vd && std::string(vd) == "wayland";
  // wayland 也归到这里：我们不建 SDL 窗口，SDL 的 wayland 后端只会白占一个连接、
  // 一帧都画不到屏上（真机表现就是停在启动器的 "NOW RUNNING"），必须换成 offscreen。
  if ((!vd || vdOffscreen || vdWayland) && wlEnvAvailable()) {
    if (!vd || vdWayland) setenv("SDL_VIDEODRIVER", "offscreen", 1);
    wlActive_ = true;
    logInfo("display: offscreen render + wl_shm present");
  }

  // 先连合成器，用 xdg_toplevel configure 给出的真实尺寸建窗口。
  // 之前在图上猜 2048×768 / 1024×1536 都会错位，因为 Weston 会把窗口缩放或居中。
  if (wlActive_) {
    // 掌机的 Weston 把两块屏当两个独立 output，一个窗口只能占一块。
    // 所以开两个顶层窗口，各自全屏到 output #0 / #1，分别显示画布上/下半。
    const int lw = screen_.canvasW, lh = screen_.canvasH / 2;
    if (!wlTop_.init(lw, lh, appName.c_str(), 0)) {
      logWarn("wlTop init failed (%s), headless fallback", wlTop_.error().c_str());
      wlActive_ = false;
    } else {
      const int outs = wlTop_.outputCount();
      logInfo("display: two-surface mode, outputs=%d", outs);
      if (outs >= 2 && !wlBot_.init(lw, lh, appName.c_str(), 1)) {
        logWarn("wlBot init failed (%s) — only top screen will show", wlBot_.error().c_str());
      }
      // SDL 侧始终按画布尺寸渲染（1024x1536），贴屏时再拆成两半
      screen_.windowW = screen_.canvasW;
      screen_.windowH = screen_.canvasH;
    }
  }

#endif

  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER | SDL_INIT_EVENTS) != 0) {
    logError("SDL_Init failed: %s", SDL_GetError());
    return false;
  }
  logInfo("video driver=%s model=%s panel=%dx%d logical=1024x768 canvas=%dx%d%s",
          SDL_GetCurrentVideoDriver(), screen_.profileName.c_str(), screen_.panelW,
          screen_.panelH, screen_.canvasW, screen_.canvasH, headless_ ? " (headless)" : "");


  // 掌机上是 kiosk 全屏；用 BORDERLESS 让 compositor 自己贴满，避免
  // xdg_toplevel_set_fullscreen 在不同 Weston 版本上的差异。
  Uint32 flags = SDL_WINDOW_SHOWN | SDL_WINDOW_BORDERLESS;
  if (headless_) flags = SDL_WINDOW_HIDDEN;
  SDL_SetHint(SDL_HINT_RENDER_DRIVER, "software");
  // 不再创建 SDL 窗口：屏幕由 wl_shm 的两个 surface 直接贴，SDL 只负责把画布画到一个
  // 内存表面里。这样能绕开 offscreen/wayland 驱动创建 renderer 时的各种崩溃路径。
  (void)flags;
  logInfo("creating surface %dx%d", screen_.canvasW, screen_.canvasH);
  surface_ = SDL_CreateRGBSurfaceWithFormat(0, screen_.canvasW, screen_.canvasH, 32,
                                            SDL_PIXELFORMAT_ARGB8888);
  if (!surface_) {
    logError("CreateRGBSurface failed: %s", SDL_GetError());
    return false;
  }
  logInfo("surface created ok");

  logInfo("creating renderer");
  renderer_ = SDL_CreateSoftwareRenderer(surface_);
  if (!renderer_) {
    logError("CreateSoftwareRenderer failed: %s", SDL_GetError());
    return false;
  }
  SDL_RendererInfo ri{};
  SDL_GetRendererInfo(renderer_, &ri);
  logInfo("renderer=%s flags=0x%x", ri.name ? ri.name : "?", ri.flags);

  SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
  SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);

  canvas_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET,
                              screen_.canvasW, screen_.canvasH);
  if (!canvas_) {
    logError("canvas texture failed: %s", SDL_GetError());
    return false;
  }

#ifndef BANANA
  if (wlActive_) {
    wlPixels_.assign((size_t)screen_.windowW * (size_t)screen_.windowH * 4u, 0);
  }
#endif

#ifdef BANANA
  if (!headless_ && !drm_.init(screen_.panelW, screen_.panelH)) {
    logError("BananaDrm init failed");
    return false;
  }
  if (!headless_ && drm_.panelWidth() > 0 && drm_.panelHeight() > 0) {
    screen_.panelW = drm_.panelWidth();
    screen_.panelH = drm_.panelHeight();
    logInfo("display: panel %dx%d logical 1024x768 (scale %.3f)",
            screen_.panelW, screen_.panelH, (double)screen_.panelW / 1024.0);
  }
#endif

  initEvdev();
  inited_ = true;
  return true;
}

void Platform::shutdown() {
  for (auto& e : evdev_) {
    if (e.fd >= 0) close(e.fd);
  }
  evdev_.clear();
  if (canvas_) SDL_DestroyTexture(canvas_);
  canvas_ = nullptr;
  if (renderer_) SDL_DestroyRenderer(renderer_);
  renderer_ = nullptr;
  if (surface_) SDL_FreeSurface(surface_);
  surface_ = nullptr;
  if (window_) SDL_DestroyWindow(window_);
  window_ = nullptr;
#ifdef BANANA
  drm_.shutdown();
#endif
  if (inited_) SDL_Quit();
  inited_ = false;
}

void Platform::setTopVisible(bool v) {
#ifdef BANANA
  (void)v;
#else
  if (!headless_) wlTop_.setVisible(v);
#endif
}

void Platform::presentBottomGles(const duo::GlesLayer& chrome, const duo::GlesLayer& cards,
                                 int cardsX, int cardsY, int cardsW, int cardsH, int scrollY,
                                 const duo::GlesLayer* overlay) {
#ifdef BANANA
  if (headless_) return;
  if (drm_.presentBottomGles(chrome, cards, cardsX, cardsY, cardsW, cardsH, scrollY, false,
                              overlay)) {
    glesBottomActive_ = true;
  }
#else
  (void)chrome; (void)cards; (void)cardsX; (void)cardsY; (void)cardsW; (void)cardsH;
  (void)scrollY;
#endif
}

void Platform::presentTopGles(const duo::GlesLayer& top) {
#ifdef BANANA
  if (headless_) return;
  if (drm_.presentTopGles(top, false)) glesTopActive_ = true;
#else
  (void)top;
#endif
}

void Platform::begin() {
  glesBottomActive_ = false;
  glesTopActive_ = false;
  SDL_SetRenderTarget(renderer_, canvas_);
  SDL_RenderSetViewport(renderer_, nullptr);
  SDL_RenderSetClipRect(renderer_, nullptr);
  SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
  SDL_RenderClear(renderer_);
}

void Platform::end() {
  // 回主 target：横屏口径 —— 左=上屏，右=下屏
  SDL_SetRenderTarget(renderer_, nullptr);
  SDL_RenderSetViewport(renderer_, nullptr);
  SDL_RenderSetClipRect(renderer_, nullptr);
  SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
  SDL_RenderClear(renderer_);

  if (screen_.windowW == screen_.canvasW && screen_.windowH == screen_.canvasH) {
    // 竖版窗口：画布与窗口同尺寸，整幅贴上（上屏=上半，下屏=下半）
    SDL_RenderCopy(renderer_, canvas_, nullptr, nullptr);
  } else if (screen_.windowW == screen_.canvasW * 2 &&
             screen_.windowH == screen_.canvasH / 2) {
    // 横版窗口：左=上屏，右=下屏（逻辑 1024x768）
    const int lw = screen_.canvasW, lh = screen_.canvasH / 2;
    SDL_Rect topSrc{0, 0, lw, lh};
    SDL_Rect topDst{0, 0, lw, lh};
    SDL_Rect botSrc{0, lh, lw, lh};
    SDL_Rect botDst{lw, 0, lw, lh};
    SDL_RenderCopy(renderer_, canvas_, &topSrc, &topDst);
    SDL_RenderCopy(renderer_, canvas_, &botSrc, &botDst);
  } else {
    // 其他尺寸（例如单个 1024×768 面板）：等比缩放整幅并居中，
    // 至少保证内容完整可见，而不是被裁成一半。
    SDL_RenderCopy(renderer_, canvas_, nullptr, nullptr);
  }

#ifdef BANANA
  if (!headless_) {
    bool includeTop = !drm_.videoActive() && !glesTopActive_;
    bool includeBottom = !glesBottomActive_;
    int flips = 0;
    if (includeTop || includeBottom) {
      if (!drm_.presentUI(surface_->pixels, surface_->pitch, screen_.canvasW, screen_.canvasH,
                          includeTop, includeBottom, false)) {
        logWarn("banana presentUI failed");
      }
      if (includeTop) ++flips;
      if (includeBottom) ++flips;
    }
    if (glesTopActive_) ++flips;
    if (glesBottomActive_) ++flips;
    if (flips > 0 && !drm_.waitFlips(flips)) logWarn("banana: batched flip wait failed");
  }
  return;
#endif

#ifndef BANANA
  if (wlActive_) {
    // 离屏渲染的结果分两半贴到两个 surface；读之前不能 Present（software 下会翻转缓冲）
    const int pitch = screen_.windowW * 4;
    if (SDL_RenderReadPixels(renderer_, nullptr, SDL_PIXELFORMAT_ARGB8888, wlPixels_.data(),
                             pitch) == 0) {
      const int lw = screen_.canvasW, lh = screen_.canvasH / 2;
      const size_t half = (size_t)lw * (size_t)lh * 4u;
      bool okTop = wlTop_.present(wlPixels_.data(), lw, lh);
      bool okBot = true;
      if (wlBot_.ok()) {
        okBot = wlBot_.present(wlPixels_.data() + half, lw, lh);
      }
      frameDropped_ = !okTop || !okBot;
    } else {
      logWarn("RenderReadPixels failed: %s", SDL_GetError());
    }
    wlTop_.pump();
    if (wlBot_.ok()) wlBot_.pump();
    return;
  }

#endif

  if (!headless_) SDL_RenderPresent(renderer_);
}

void Platform::setVideoActive(bool on) {
  videoActive_ = on;
#ifdef BANANA
  drm_.setVideoActive(on);
#endif
}

BananaDrm* Platform::display() {
#ifdef BANANA
  return &drm_;
#else
  return nullptr;
#endif
}

void Platform::pushCanvas() {
  SDL_SetRenderTarget(renderer_, canvas_);
  SDL_RenderSetViewport(renderer_, nullptr);
  SDL_RenderSetClipRect(renderer_, nullptr);
}

void Platform::popTarget() {
  SDL_SetRenderTarget(renderer_, canvas_);
}

bool Platform::saveFrame(const std::string& path) {
  SDL_Surface* out = SDL_CreateRGBSurfaceWithFormat(0, screen_.windowW, screen_.windowH, 32,
                                                    SDL_PIXELFORMAT_ARGB8888);
  if (!out) return false;
  if (SDL_RenderReadPixels(renderer_, nullptr, SDL_PIXELFORMAT_ARGB8888, out->pixels, out->pitch) !=
      0) {
    SDL_FreeSurface(out);
    logError("RenderReadPixels failed: %s", SDL_GetError());
    return false;
  }
  bool ok = SDL_SaveBMP(out, path.c_str()) == 0;
  SDL_FreeSurface(out);
  logInfo("saveFrame %s -> %s", path.c_str(), ok ? "ok" : SDL_GetError());
  return ok;
}

// ---------------------------------------------------------------- 输入
void Platform::dumpInputs() {
  logInfo("--- /dev/input scan ---");
  for (int i = 0; i < 32; ++i) {
    std::string path = "/dev/input/event" + std::to_string(i);
    int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK);
    if (fd < 0) continue;
    char name[256] = {0};
    ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
    unsigned long keybits[(KEY_MAX + 1 + 63) / 64] = {0};
    ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits);
    unsigned long absbits[(ABS_MAX + 1 + 63) / 64] = {0};
    ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absbits)), absbits);
    auto hk = [&](int c) { return (keybits[c / 64] >> (c % 64)) & 1UL; };
    auto ha = [&](int c) { return (absbits[c / 64] >> (c % 64)) & 1UL; };
    int xc = ha(ABS_MT_POSITION_X) ? ABS_MT_POSITION_X : ABS_X;
    int yc = ha(ABS_MT_POSITION_Y) ? ABS_MT_POSITION_Y : ABS_Y;
    struct input_absinfo xi {}, yi {};
    int xr = ioctl(fd, EVIOCGABS(xc), &xi) == 0 ? 1 : 0;
    int yr = ioctl(fd, EVIOCGABS(yc), &yi) == 0 ? 1 : 0;
    logInfo("scan %s name=\"%s\" mt=%d absXY=%d touch=%d south=%d range=%d..%d / %d..%d",
            path.c_str(), name, ha(ABS_MT_POSITION_X) && ha(ABS_MT_POSITION_Y),
            ha(ABS_X) && ha(ABS_Y), hk(BTN_TOUCH), hk(BTN_SOUTH), xr ? xi.minimum : 0,
            xr ? xi.maximum : 0, yr ? yi.minimum : 0, yr ? yi.maximum : 0);
    close(fd);
  }
  logInfo("--- end scan ---");
}

void Platform::dumpTouchEvents(int seconds) {
  int fd = -1;
  char name[256] = {0};
  for (int i = 0; i < 32 && fd < 0; ++i) {
    std::string path = "/dev/input/event" + std::to_string(i);
    int f = open(path.c_str(), O_RDONLY | O_NONBLOCK);
    if (f < 0) continue;
    unsigned long absbits[(ABS_MAX + 1 + 63) / 64] = {0};
    ioctl(f, EVIOCGBIT(EV_ABS, sizeof(absbits)), absbits);
    auto ha = [&](int c) { return (absbits[c / 64] >> (c % 64)) & 1UL; };
    if (ha(ABS_MT_POSITION_X) || ha(ABS_X)) {
      fd = f;
      ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
      logInfo("touch-test: watching %s (%s) for %d s, 现在请点屏幕", path.c_str(), name, seconds);
    } else {
      close(f);
    }
  }
  if (fd < 0) {
    logWarn("touch-test: no touch device found");
    return;
  }
  struct input_event ev {};
  int printed = 0;
  Uint32 t0 = SDL_GetTicks();
  while (SDL_GetTicks() - t0 < static_cast<Uint32>(seconds) * 1000) {
    ssize_t n = read(fd, &ev, sizeof(ev));
    if (n != static_cast<ssize_t>(sizeof(ev))) {
      usleep(2000);
      continue;
    }
    if (ev.type == EV_SYN) continue;
    if (printed < 60) {
      ++printed;
      const char* kind = ev.type == EV_KEY ? "KEY" : (ev.type == EV_ABS ? "ABS" : "OTH");
      logInfo("touch-test: %s code=%d value=%d", kind, ev.code, ev.value);
    }
  }
  close(fd);
  logInfo("touch-test: done, %d raw events", printed);
}

void Platform::initEvdev() {
  // 掌机启动器会在拉起应用前把 tpctrl 置 1 禁用触摸输入（见 BiliMusic.sh 注释）。
  // 从菜单启动时下屏就完全收不到事件：GPIO 中断照常触发，但驱动不上报坐标，
  // read 永远返回 EAGAIN。这里无条件恢复；SSH 启动时它本来也是 0，无副作用。
  if (FILE* tp = std::fopen("/sys/class/anbernic_misc/tpctrl", "w")) {
    std::fputc('0', tp);
    std::fclose(tp);
    logInfo("touch: tpctrl restored to 0 (menu launcher disables touch)");
  }
  for (int i = 0; i < 32; ++i) {
    std::string path = "/dev/input/event" + std::to_string(i);
    int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK);
    if (fd < 0) continue;

    char name[256] = {0};
    if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) < 0) {
      close(fd);
      continue;
    }
    unsigned long keybits[(KEY_MAX + 1 + 63) / 64] = {0};
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits) < 0) {
      close(fd);
      continue;
    }
    auto hasKey = [&](int code) {
      return (keybits[code / 64] >> (code % 64)) & 1UL;
    };
    // 触摸屏：有 ABS_MT_POSITION_X/Y 或多点/单点触摸轴
    unsigned long absbits[(ABS_MAX + 1 + 63) / 64] = {0};
    bool hasAbs = ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absbits)), absbits) >= 0;
    auto hasAbsAxis = [&](int code) {
      return hasAbs && ((absbits[code / 64] >> (code % 64)) & 1UL);
    };
    bool isTouch = hasAbsAxis(ABS_MT_POSITION_X) && hasAbsAxis(ABS_MT_POSITION_Y);
    if (!isTouch && (hasAbsAxis(ABS_X) && hasAbsAxis(ABS_Y) && hasKey(BTN_TOUCH))) isTouch = true;

    // 只收带手柄按键的设备或触摸屏，跳过纯键盘
    bool isPad = hasKey(BTN_SOUTH) || hasKey(BTN_DPAD_UP) || hasKey(BTN_TL) || hasKey(BTN_MODE);
    std::string lname = lowerAscii(name);
    if (lname.find("keyboard") != std::string::npos && !isPad) isPad = false;
    if (!isPad && !isTouch) {
      // 不采用也记一笔：真机查"触屏到底有没有"全靠这行
      logInfo("evdev skip: %s (%s)", path.c_str(), name);
      close(fd);
      continue;
    }
    FdSource src;
    src.fd = fd;
    src.name = name;
    src.path = path;
    src.isTouch = isTouch;
    if (isTouch) {
      struct input_absinfo xi {}, yi {};
      int xc = hasAbsAxis(ABS_MT_POSITION_X) ? ABS_MT_POSITION_X : ABS_X;
      int yc = hasAbsAxis(ABS_MT_POSITION_Y) ? ABS_MT_POSITION_Y : ABS_Y;
      if (ioctl(fd, EVIOCGABS(xc), &xi) == 0) { src.minX = xi.minimum; src.maxX = xi.maximum; }
      if (ioctl(fd, EVIOCGABS(yc), &yi) == 0) { src.minY = yi.minimum; src.maxY = yi.maximum; }
      logInfo("evdev touch: %s (%s) x=%d..%d y=%d..%d", path.c_str(), name, src.minX, src.maxX,
              src.minY, src.maxY);
      // 不独占：evdev 允许多个 reader 各收一份事件，共享读取即可。
      // 实测 grab 之后合成器侧的 libinput 认为设备消失并 EVIOCREVOKE，
      // 我们这边反而一个事件都收不到（只有干脆不 grab 才稳定）。
      logInfo("evdev touch: shared mode (no grab) on %s", path.c_str());
    }
    if (!isTouch) {
      int ax = -1, ay = -1;
      // RG DS Plus 实测：左摇杆物理横轴是 ABS_Z，物理纵轴是 ABS_RX；
      // 不能按常见手柄的 RX/RY 去套，否则左右推杆会变成上下滚动。
      if (lname.find("anbernic") != std::string::npos && hasAbsAxis(ABS_RX) &&
          hasAbsAxis(ABS_Z)) {
        ax = ABS_Z;
        ay = ABS_RX;
        logInfo("evdev stick: ANBERNIC mapping X=ABS_Z Y=ABS_RX");
      } else if (hasAbsAxis(ABS_X) && hasAbsAxis(ABS_Y)) {
        ax = ABS_X;
        ay = ABS_Y;
      } else if (hasAbsAxis(ABS_RX) && hasAbsAxis(ABS_RY)) {
        ax = ABS_RX;
        ay = ABS_RY;
      }
      if (ax >= 0) {
        struct input_absinfo xi {}, yi {};
        if (ioctl(fd, EVIOCGABS(ax), &xi) == 0 && ioctl(fd, EVIOCGABS(ay), &yi) == 0) {
          src.hasStick = true;
          src.axisX = ax;
          src.axisY = ay;
          src.axisMinX = xi.minimum;
          src.axisMaxX = xi.maximum;
          src.axisMinY = yi.minimum;
          src.axisMaxY = yi.maximum;
          logInfo("evdev stick: %s axis %d/%d range %d..%d %d..%d", path.c_str(), ax, ay,
                  xi.minimum, xi.maximum, yi.minimum, yi.maximum);
        }
      }
    }
    evdev_.push_back(src);
    if (!isTouch) logInfo("evdev: %s (%s)", path.c_str(), name);
  }
  if (evdev_.empty()) logWarn("no gamepad evdev device found (keyboard fallback active)");
}

namespace {
int mapEvdevKey(int code) {
  // RGDS 系列固件按键值（与标准 Linux BTN_* 宏不一致，这里以实测固件码为准）
  switch (code) {
    case BTN_DPAD_UP: return static_cast<int>(Btn::Up);
    case BTN_DPAD_DOWN: return static_cast<int>(Btn::Down);
    case BTN_DPAD_LEFT: return static_cast<int>(Btn::Left);
    case BTN_DPAD_RIGHT: return static_cast<int>(Btn::Right);
#ifdef BANANA
    // BananaOS retrogame_joypad: DTS labels BTN-SOUTH "BTN-B", BTN-EAST "BTN-A"
    case 304: return static_cast<int>(Btn::B);
    case 305: return static_cast<int>(Btn::A);
    case 307: return static_cast<int>(Btn::X);
    case 308: return static_cast<int>(Btn::Y);
    case 310: return static_cast<int>(Btn::L1);
    case 311: return static_cast<int>(Btn::R1);
    case 312: return static_cast<int>(Btn::L2);
    case 313: return static_cast<int>(Btn::R2);
    case 314: return static_cast<int>(Btn::Select);
    case 315: return static_cast<int>(Btn::Start);
    case 316: return static_cast<int>(Btn::Quit);
#else
    case 304: return static_cast<int>(Btn::A);      // BTN_SOUTH
    case 305: return static_cast<int>(Btn::B);      // BTN_EAST
    case 306: return static_cast<int>(Btn::Y);      // 实机 Y
    case 307: return static_cast<int>(Btn::X);      // 实机 X（按 X 弹幕）
    case 308: return static_cast<int>(Btn::L1);     // 实机 L1
    case 309: return static_cast<int>(Btn::R1);     // 实机 R1
    case 310: return static_cast<int>(Btn::Select); // 实机 SELECT
    case 311: return static_cast<int>(Btn::Start);  // 实机 START
    case 312: return static_cast<int>(Btn::L2);
    case 313: return static_cast<int>(Btn::R2);
    case 314: return static_cast<int>(Btn::L2);     // 实机 L2
    case 315: return static_cast<int>(Btn::R2);     // 实机 R2
    case 316: return static_cast<int>(Btn::Quit);   // MODE 退出
#endif
    case KEY_BACK: return static_cast<int>(Btn::Menu);
    case KEY_POWER: return static_cast<int>(Btn::Power);
    case KEY_VOLUMEUP: return static_cast<int>(Btn::VolUp);
    case KEY_VOLUMEDOWN: return static_cast<int>(Btn::VolDown);
    default: return -1;
  }
}
}  // namespace

bool Platform::reopenTouch(FdSource& src) {
  int fd = open(src.path.c_str(), O_RDONLY | O_NONBLOCK);
  if (fd < 0) {
    logWarn("touch: reopen %s failed (%s)", src.path.c_str(), std::strerror(errno));
    return false;
  }
  if (src.fd >= 0) close(src.fd);
  src.fd = fd;
  src.touching = false;
  src.logged = false;
  logInfo("touch: reopened %s (shared mode)", src.path.c_str());
  return true;
}

void Platform::checkTouchReopen() {
  double t = nowSeconds();
  if (touchReopenAt_ == 0) {
    touchReopenAt_ = t + 2.5;  // 启动 2.5 秒后主动重开一次
    return;
  }
  if (t < touchReopenAt_) return;
  touchReopenAt_ = 1e18;
  for (auto& src : evdev_) {
    if (src.isTouch) reopenTouch(src);
  }
}

void Platform::pollEvdev(InputState& in) {
  // evdev 只在状态变化时发事件；每帧新建 InputState，必须把仍按住的键补回来，
  // 否则“按住方向键连续移动”从第二帧起就失效，手感就是按一下只动一格。
  for (int i = 0; i < kBtnCount; ++i) {
    if (rawDown_[i]) in.down[i] = true;
  }
  checkTouchReopen();
  struct input_event ev {};
  for (auto& src : evdev_) {
    for (;;) {
      ssize_t n = read(src.fd, &ev, sizeof(ev));
      if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
        if (src.isTouch && touchErrLogged_ < 8) {
          ++touchErrLogged_;
          logWarn("touch: read failed errno=%d (%s)", errno, std::strerror(errno));
        }
        if (src.isTouch && errno == ENODEV) reopenTouch(src);
        break;
      }
      if (n != static_cast<ssize_t>(sizeof(ev))) break;
      if (src.isTouch && touchRawLogged_ < 60) {
        ++touchRawLogged_;
        logInfo("raw touch ev type=%d code=%d value=%d", ev.type, ev.code, ev.value);
      }
      if (ev.type == EV_KEY) {
        if (ev.value == 2) continue;  // 只处理 0/1，value==2 是自动重复
        if (src.isTouch) {
          if (ev.code == BTN_TOUCH || ev.code == BTN_TOOL_FINGER) {
            bool now = (ev.value == 1);
            if (now && !src.touching) {
              src.touching = true;
              src.haveStart = false;
              in.touchPressed = true;
              if (!src.logged) {
                src.logged = true;
                logInfo("touch: first contact via BTN_TOUCH (%s)", ev.code == BTN_TOUCH ? "BTN_TOUCH" : "BTN_TOOL_FINGER");
              }
            } else if (!now && src.touching) {
              src.touching = false;
              in.touchReleased = true;
            }
            in.touchAvailable = true;
          }
          continue;
        }
        int b = mapEvdevKey(ev.code);
        if (b < 0) continue;
        rawDown_[b] = (ev.value == 1);
        if (ev.value == 1) {
          in.down[b] = true;
          if (!in.pressed[b]) in.pressed[b] = true;
          downSince_[b] = nowSeconds();
          repeatDone_[b] = false;
        } else {
          in.down[b] = false;
          in.released[b] = true;
          nextRepeat_[b] = 0;
        }
      } else if (ev.type == EV_SYN) {
        if (src.isTouch && src.touching && !src.haveStart) {
          src.startRawX = src.rawX;
          src.startRawY = src.rawY;
          src.haveStart = true;
        }
      } else if (ev.type == EV_ABS) {
        if (src.isTouch) {
          if (ev.code == ABS_MT_POSITION_X || ev.code == ABS_X) {
            src.rawX = ev.value;
            src.seen = true;
          } else if (ev.code == ABS_MT_POSITION_Y || ev.code == ABS_Y) {
            src.rawY = ev.value;
            src.seen = true;
          } else if (ev.code == ABS_MT_TRACKING_ID) {
            // 不少电容屏（含 goodix/gt9xx）不靠 BTN_TOUCH 表示接触，
            // 而是用 tracking id：>=0 表示按下，-1 表示抬起
            bool now = (ev.value >= 0);
            if (now && !src.touching) {
              src.touching = true;
              src.haveStart = false;
              in.touchPressed = true;
              in.touchAvailable = true;
              if (!src.logged) {
                src.logged = true;
                logInfo("touch: first contact via ABS_MT_TRACKING_ID");
              }
            } else if (!now && src.touching) {
              src.touching = false;
              in.touchReleased = true;
            }
          }
          continue;
        }
        if (ev.code == ABS_HAT0X) {
          if (ev.value < 0) {
            in.down[static_cast<int>(Btn::Left)] = true;
            in.pressed[static_cast<int>(Btn::Left)] = true;
          } else if (ev.value > 0) {
            in.down[static_cast<int>(Btn::Right)] = true;
            in.pressed[static_cast<int>(Btn::Right)] = true;
          }
        } else if (ev.code == ABS_HAT0Y) {
          if (ev.value < 0) {
            in.down[static_cast<int>(Btn::Up)] = true;
            in.pressed[static_cast<int>(Btn::Up)] = true;
          } else if (ev.value > 0) {
            in.down[static_cast<int>(Btn::Down)] = true;
            in.pressed[static_cast<int>(Btn::Down)] = true;
          }
        } else if (src.hasStick && (ev.code == src.axisX || ev.code == src.axisY ||
                                   ev.code == ABS_RZ || ev.code == ABS_Z)) {
          auto norm = [](int v, int lo, int hi) {
            if (hi <= lo) return 0.0f;
            float t = (static_cast<float>(v - lo) / static_cast<float>(hi - lo)) * 2.0f - 1.0f;
            if (std::fabs(t) < 0.18f) t = 0.0f;
            return std::clamp(t, -1.0f, 1.0f);
          };
          if (ev.code == src.axisX) {
            in.axisX = norm(ev.value, src.axisMinX, src.axisMaxX);
            padX_ = in.axisX;
          } else {
            float v = norm(ev.value, src.axisMinY, src.axisMaxY);
            // RY 是主纵轴；RZ/Z 作为备用（有些批次布线不同），取绝对值大者
            if (ev.code == src.axisY) padY_ = v;
            else padY2_ = v;
            in.axisY = std::fabs(padY2_) > std::fabs(padY_) ? padY2_ : padY_;
            static double lastAbsLog = 0;
            double now = nowSeconds();
            if (std::fabs(v) > 0.5 && now - lastAbsLog > 1.0) {
              lastAbsLog = now;
              logInfo("stick raw code=%d value=%d norm=%.2f", ev.code, ev.value, v);
            }
          }
        }
      }
    }
  }
  // 触摸坐标换算：原始轴值 → 单屏像素 → 画布（下屏，y 偏移一个面板高度）
  for (auto& src : evdev_) {
    if (!src.isTouch || !src.seen) continue;
    in.touchAvailable = true;
    // The UI is always laid out in logical 1024x768 per screen; map the
    // digitizer's raw ABS range into that space regardless of the physical
    // panel mode (RG DS 640x480, RG DS Plus 1024x768).
    int pw = screen_.canvasW > 0 ? screen_.canvasW : 1024;
    int ph = screen_.canvasH / 2 > 0 ? screen_.canvasH / 2 : 768;
    int spanX = (src.maxX > src.minX) ? (src.maxX - src.minX) : 1;
    int spanY = (src.maxY > src.minY) ? (src.maxY - src.minY) : 1;
    int px = (src.rawX - src.minX) * pw / spanX;
    int py = (src.rawY - src.minY) * ph / spanY;
    if (px < 0) px = 0;
    if (px > pw - 1) px = pw - 1;
    if (py < 0) py = 0;
    if (py > ph - 1) py = ph - 1;
    // 触摸屏物理上就是下面那块屏；画布是上下拼接，所以 y 加一个面板高度
    in.touchX = px;
    in.touchY = py + ph;
    if (src.haveStart) {
      int sx = (src.startRawX - src.minX) * pw / spanX;
      int sy = (src.startRawY - src.minY) * ph / spanY;
      in.touchStartX = std::clamp(sx, 0, pw - 1);
      in.touchStartY = std::clamp(sy, 0, ph - 1) + ph;
      in.touchStartValid = true;
    }
    in.touchDown = src.touching;
    break;
  }

  // 十字键不做按住连发：用户明确不需要，按住只保持当前状态，避免误触连跳。
  (void)nextRepeat_;
}

void Platform::pollKeyboard(InputState& in) {
  auto press = [&](Btn b) {
    int i = static_cast<int>(b);
    in.down[i] = true;
    in.pressed[i] = true;
    downSince_[i] = nowSeconds();
  };
  auto release = [&](Btn b) {
    int i = static_cast<int>(b);
    in.down[i] = false;
    in.released[i] = true;
  };
  const Uint8* ks = SDL_GetKeyboardState(nullptr);
  struct KMap {
    SDL_Scancode sc;
    Btn b;
  };
  static const KMap kMap[] = {
      {SDL_SCANCODE_UP, Btn::Up},       {SDL_SCANCODE_DOWN, Btn::Down},
      {SDL_SCANCODE_LEFT, Btn::Left},   {SDL_SCANCODE_RIGHT, Btn::Right},
      {SDL_SCANCODE_W, Btn::Up},        {SDL_SCANCODE_S, Btn::Down},
      {SDL_SCANCODE_A, Btn::Left},      {SDL_SCANCODE_D, Btn::Right},
      {SDL_SCANCODE_RETURN, Btn::A},    {SDL_SCANCODE_SPACE, Btn::A},
      {SDL_SCANCODE_J, Btn::A},         {SDL_SCANCODE_ESCAPE, Btn::B},
      {SDL_SCANCODE_K, Btn::B},         {SDL_SCANCODE_U, Btn::X},
      {SDL_SCANCODE_I, Btn::Y},         {SDL_SCANCODE_Q, Btn::L1},
      {SDL_SCANCODE_E, Btn::R1},        {SDL_SCANCODE_TAB, Btn::Start},
      {SDL_SCANCODE_F1, Btn::Menu},     {SDL_SCANCODE_RSHIFT, Btn::Select},
  };
  for (const auto& m : kMap) {
    if (SDL_GetKeyboardState(nullptr)[m.sc]) {
      int i = static_cast<int>(m.b);
      if (!in.down[i]) press(m.b);
    } else {
      int i = static_cast<int>(m.b);
      if (in.down[i] && !rawDown_[i]) release(m.b);
    }
  }
  (void)ks;
}

bool Platform::pumpEvents(InputState& in) {
  bool alive = true;
  in.axisX = padX_;
  in.axisY = std::fabs(padY2_) > std::fabs(padY_) ? padY2_ : padY_;
  SDL_Event e;
  while (SDL_PollEvent(&e)) {
    if (e.type == SDL_QUIT) {
      // headless（dummy 驱动 / --shot 调试）下 SDL 会立刻投递 QUIT，忽略它
      if (headless_) continue;
      in.pressed[static_cast<int>(Btn::Quit)] = true;
      alive = false;
    }
  }
  pollKeyboard(in);
  pollEvdev(in);
  return alive;
}

}  // namespace fq
