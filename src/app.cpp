#include <cstring>
// bili-rg-ds-plus —— 双屏壳：左/上屏视频，右/下屏浏览与播放控制台
#include "app.h"
#include "core.h"
#include "danmaku.h"
#include "volume.h"
#include "quality.h"
#include "http.h"

#include <sys/stat.h>
#include <dirent.h>
#include "third_party/qrcodegen.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>
#include <unistd.h>
#include <vector>

#include "ui_kit.h"

namespace duo {

namespace {
struct CacheEnt { time_t mtime; long long size; std::string path; };
bool endsWith(const std::string& s, const std::string& suf) {
  return s.size() >= suf.size() && s.compare(s.size() - suf.size(), suf.size(), suf) == 0;
}
void ensureDir(const std::string& d) { ::mkdir(d.c_str(), 0755); }
void dropDanmakuFile(App& app) {
  if (!app.dmPath.empty()) ::unlink(app.dmPath.c_str());
  app.dmPath.clear();
  app.dmLoaded = false;
  app.dmLoading = false;
}
}  // namespace

// 启动时清理旧弹幕（播放结束/退出也会删）与超限封面。
void cleanupCaches(const fq::Paths& p) {
  std::string dmDir = p.cache + "/danmaku";
  ensureDir(p.cache);
  ensureDir(dmDir);
  // 旧版本存在 data/danmaku_*.ass
  if (DIR* d = ::opendir(p.data.c_str())) {
    while (dirent* e = ::readdir(d)) {
      std::string n = e->d_name;
      if (n.rfind("danmaku_", 0) == 0 && endsWith(n, ".ass")) ::unlink((p.data + "/" + n).c_str());
    }
    ::closedir(d);
  }
  if (DIR* d = ::opendir(dmDir.c_str())) {
    while (dirent* e = ::readdir(d)) {
      std::string n = e->d_name;
      if (endsWith(n, ".ass")) ::unlink((dmDir + "/" + n).c_str());
    }
    ::closedir(d);
  }
  // 封面按 mtime 近似 LRU：最多 1800 张 / 120MB。下载过的会重新下，不会丢功能。
  std::string covDir = p.cache + "/covers";
  const size_t kMaxFiles = 1800;
  const long long kMaxBytes = 120LL << 20;
  std::vector<CacheEnt> ents;
  long long total = 0;
  if (DIR* d = ::opendir(covDir.c_str())) {
    while (dirent* e = ::readdir(d)) {
      std::string n = e->d_name;
      if (n == "." || n == "..") continue;
      std::string path = covDir + "/" + n;
      struct stat st{};
      if (::stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
      ents.push_back({st.st_mtime, (long long)st.st_size, path});
      total += st.st_size;
    }
    ::closedir(d);
  }
  std::sort(ents.begin(), ents.end(), [](const CacheEnt& a, const CacheEnt& b) { return a.mtime < b.mtime; });
  size_t i = 0;
  while (i < ents.size() && (ents.size() - i > kMaxFiles || total > kMaxBytes)) {
    ::unlink(ents[i].path.c_str());
    total -= ents[i].size;
    ++i;
  }
  fq::logInfo("cache cleanup: covers kept=%d bytes=%lld danmaku=cleared",
              (int)(ents.size() - i), total);
}

void clearCaches(const fq::Paths& p) {
  for (const char* sub : {"/covers", "/danmaku"}) {
    std::string dir = p.cache + sub;
    if (DIR* d = ::opendir(dir.c_str())) {
      while (dirent* e = ::readdir(d)) {
        std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        ::unlink((dir + "/" + n).c_str());
      }
      ::closedir(d);
    }
  }
  fq::logInfo("cache cleared: covers+danmaku");
}

void selectDynamic(App& app, int idx, bool force);
void loadDynamics(App& app, bool force);
void loadMoreDynamics(App& app);
static void fetchSearchPage(App& app, const std::string& q, int page, bool append);
static void fetchSearchOther(App& app, int tab, int page, bool append);
static void switchSearchTab(App& app, int dir);
namespace {

namespace theme = fq::theme;
namespace kit = fq::kit;
using fq::nowClockString;
using fq::utf8Decode;
using fq::utf8Encode;
using fq::utf8Head;

constexpr int W = 1024;
constexpr int H = 768;
constexpr int PANEL = 768;
constexpr int CANVAS_H = 1536;

constexpr int RAIL_W = 96;
constexpr int APPBAR_H = 64;
constexpr int TABS_H = 54;
constexpr int MODE_H = 46;
constexpr int MODE_Y = CANVAS_H - MODE_H;

constexpr int PAD = 28;
constexpr int CONTENT_X = RAIL_W + PAD;
constexpr int CONTENT_W = W - CONTENT_X - PAD;
constexpr int HOME_TOP = PANEL + APPBAR_H + TABS_H + 16;
constexpr int BOTTOM = MODE_Y;

constexpr int COLS = 3;
constexpr int GAP_X = 20;
constexpr int GAP_Y = 22;
constexpr int CARD_W = (CONTENT_W - GAP_X * (COLS - 1)) / COLS;
constexpr int COVER_H = CARD_W * 9 / 16;
constexpr int LINE_H = 27;
constexpr int CARD_H = COVER_H + 10 + LINE_H * 2 + 26;

constexpr SDL_Color WHITE{255, 255, 255, 255};
constexpr SDL_Color BLACK{0, 0, 0, 255};

bool hit(const InputState& in, Btn b) {
  const int i = static_cast<int>(b);
  return in.pressed[i] || in.repeat[i];
}
bool tap(const InputState& in, Btn b) { return in.pressed[static_cast<int>(b)]; }

int clampInt(int v, int lo, int hi) { return std::max(lo, std::min(hi, v)); }

SDL_Color hsv(float h, float s, float v) {
  h = std::fmod(h, 360.f);
  if (h < 0) h += 360.f;
  float c = v * s;
  float x = c * (1 - std::fabs(std::fmod(h / 60.f, 2.f) - 1));
  float m = v - c;
  float r = 0, g = 0, b = 0;
  if (h < 60) { r = c; g = x; }
  else if (h < 120) { r = x; g = c; }
  else if (h < 180) { g = c; b = x; }
  else if (h < 240) { g = x; b = c; }
  else if (h < 300) { r = x; b = c; }
  else { r = c; b = x; }
  return SDL_Color{static_cast<Uint8>((r + m) * 255), static_cast<Uint8>((g + m) * 255),
                   static_cast<Uint8>((b + m) * 255), 255};
}

std::string fmtTime(double sec) {
  if (!std::isfinite(sec) || sec < 0) sec = 0;
  int t = static_cast<int>(sec);
  char buf[16];
  std::snprintf(buf, sizeof(buf), "%d:%02d", t / 60, t % 60);
  return buf;
}

void focusRing(Canvas& c, const SDL_Rect& r, int radius) {
  // One clean pink rounded frame, matching the selected-card language; no
  // black/white halo. 3 px keeps the 38 px settings rows inside their 44 px pitch.
  SDL_Rect o{r.x - 3, r.y - 3, r.w + 6, r.h + 6};
  c.roundRectOutline(o, radius + 3, 3, theme::ACCENT);
}

void drawCoverArt(Canvas& c, const SDL_Rect& r, const std::string& title, int seed, bool big) {
  SDL_Color a = hsv(static_cast<float>(seed) * 47.f + 190.f, 0.58f, big ? 0.52f : 0.48f);
  SDL_Color b = hsv(static_cast<float>(seed) * 47.f + 280.f, 0.70f, 0.17f);
  c.gradientVTop(r, big ? 18 : 16, a, b);

  const int cx = r.x + r.w * 3 / 4;
  const int cy = r.y + r.h / 4;
  c.circle(cx, cy, r.h / 3, theme::withAlpha(WHITE, big ? 16 : 12));
  c.circle(r.x + r.w / 5, r.y + r.h * 3 / 5, r.h / 4, theme::withAlpha(WHITE, big ? 10 : 8));
  c.circle(cx, cy, r.h / 5, theme::withAlpha(BLACK, 28));

  for (int i = 0; i < 4; ++i) {
    int y = r.y + r.h * 55 / 100 + i * (big ? 10 : 5);
    if (y < r.y + r.h) c.rect(SDL_Rect{r.x, y, r.w, 1}, theme::withAlpha(WHITE, 10));
  }
  if (!big) c.rect(SDL_Rect{r.x, r.y + r.h - 3, r.w, 3}, theme::withAlpha(theme::ACCENT, 110));

  std::string initial = utf8Head(title, 1);
  if (!initial.empty()) {
    c.textCenter(initial, r.x + r.w / 2, r.y + r.h / 2 - (big ? 100 : 34),
                 theme::withAlpha(WHITE, big ? 34 : 30), big ? 200 : 64);
  }
}

bool fileReadable(const std::string& p) {
  return !p.empty() && access(p.c_str(), R_OK) == 0;
}

void ensureImageDownload(App& app, const std::string& url, int w, int h) {
  if (url.empty()) return;
  std::string path = coverVariantPath(app.paths, url, w, h);
  if (path.empty() || fileReadable(path)) return;
  if (app.coverQueued.count(path) || app.coverFailed.count(path)) return;
  app.coverQueued.insert(path);
  app.tasks.post([&app, url, path, w, h] {
    std::string err, got;
    bool ok = downloadCoverVariant(app.paths, url, w, h, got, err);
    app.tasks.postMain([&app, ok, path, err] {
      app.coverQueued.erase(path);
      if (ok) {
        app.dirty = true;
      } else {
        app.coverFailed.insert(path);
        fq::logWarn("image failed: %s", err.c_str());
      }
    });
  });
}

void ensureCoverDownload(App& app, const Card& card) {
  ensureImageDownload(app, card.cover, 480, 270);
}

// 封面纹理：优先 1280，缺失时立刻用已缓存的 480 顶上，同时后台补 1280。
// 切焦点时背景不会空一拍，高清到了再无感替换。
SDL_Texture* roundedCoverTexture(App& app, const std::string& url, int radius,
                                 float aspect, const std::string& tag, int maxSide) {
  if (url.empty()) return nullptr;
  const int w = 1280, h = 720;
  std::string hi = coverVariantPath(app.paths, url, w, h);
  if (fileReadable(hi)) {
    char key[96];
    snprintf(key, sizeof key, "%s-hi:%.3f:", tag.c_str(), aspect);
    return app.canvas.imageRounded(hi, key + hi, maxSide, radius, aspect);
  }
  ensureImageDownload(app, url, w, h);
  std::string lo = coverVariantPath(app.paths, url, 480, 270);
  if (fileReadable(lo)) {
    char key[96];
    snprintf(key, sizeof key, "%s-lo:%.3f:", tag.c_str(), aspect);
    return app.canvas.imageRounded(lo, key + lo, 480, std::max(6, radius / 2), aspect);
  }
  ensureImageDownload(app, url, 480, 270);
  return nullptr;
}

SDL_Texture* coverTextureFor(App& app, const Card& card, bool big = false) {
  if (card.cover.empty()) return nullptr;
  if (big) {
    // Render the rounded cover at its destination width so the 18 px outline
    // and the alpha-rounded image have the same corner radius on screen.
    const float aspect = 600.0f / 338.0f;
    std::string hi = coverVariantPath(app.paths, card.cover, 1280, 720);
    if (fileReadable(hi))
      return app.canvas.imageRounded(hi, "topcover2-hi:" + hi, 600, 18, aspect);
    ensureImageDownload(app, card.cover, 1280, 720);
    std::string lo = coverVariantPath(app.paths, card.cover, 480, 270);
    if (fileReadable(lo))
      return app.canvas.imageRounded(lo, "topcover2-lo:" + lo, 600, 14, aspect);
    ensureImageDownload(app, card.cover, 480, 270);
    return nullptr;
  }
  std::string path = coverVariantPath(app.paths, card.cover, 480, 270);
  if (!fileReadable(path)) {
    ensureImageDownload(app, card.cover, 480, 270);
    return nullptr;
  }
  // Round only the top corners: the cover sits inside the card's rounded
  // surface and meets the card body at the bottom.
  // Render at the card's destination width so the 15 px radius here is 15 px
  // on screen (a 480 px texture would scale the radius down with it).
  return app.canvas.imageRounded(path, "cover-top:" + path, CARD_W, 16, 0.0f, true);
}

SDL_Texture* bgTextureFor(App& app, const Card& card) {
  if (card.cover.empty()) return nullptr;
  // 上屏是 4:3，背景按容器比例中心裁切，避免把 16:9 封面拉变形
  const float aspect = float(W - 16) / float(PANEL - 16);
  return roundedCoverTexture(app, card.cover, 0, aspect, "topbg", 1024);
}

SDL_Texture* faceTextureFor(App& app, const Card& card) {
  if (card.face.empty()) return nullptr;
  std::string path = coverVariantPath(app.paths, card.face, 160, 160);
  if (!fileReadable(path)) {
    ensureImageDownload(app, card.face, 160, 160);
    return nullptr;
  }
  return app.canvas.imageRounded(path, "face:" + path, 160, 80);
}

// 有真实封面就画真实封面，否则退回渐变占位；下载在后台进行。
void drawCardCover(App& app, const SDL_Rect& r, const Card& card, bool big) {
  ensureCoverDownload(app, card);
  if (SDL_Texture* tex = coverTextureFor(app, card)) {
    app.canvas.drawImageCover(tex, r);
    return;
  }
  drawCoverArt(app.canvas, r, card.title, card.seed, big);
}

void drawChevron(Canvas& c, int x, int y, int size, SDL_Color col, bool left) {
  // 用像素阶梯拼一个“<”/“>”，比字体里的尖括号更贴合掌机 UI
  int half = size / 2;
  for (int i = 0; i < half; ++i) {
    int dx = half - i;
    c.rect(SDL_Rect{x + (left ? dx : size - dx), y + i, 3, 3}, col);
    c.rect(SDL_Rect{x + (left ? dx : size - dx), y + size - i - 3, 3, 3}, col);
  }
}

void drawHomeIcon(Canvas& c, int cx, int cy, int size, SDL_Color col) {
  int h = size / 2;
  c.triangle(cx, cy - h, cx - h, cy, cx + h, cy, col);
  c.rect(SDL_Rect{cx - h + 3, cy, h * 2 - 6, h - 2}, col);
  c.rect(SDL_Rect{cx - 3, cy + h / 3, 6, h - h / 3 - 2}, theme::SURFACE);
}

void drawKeycap(Canvas& c, int x, int y, const std::string& label) {
  int tw = c.measure(label, 15);
  int w = std::max(30, tw + 16);
  SDL_Rect r{x, y, w, 28};
  c.roundRect(r, 8, theme::SURFACE3);
  c.roundRectOutline(r, 8, 1, theme::LINE);
  c.textCenter(label, x + w / 2, y + (28 - c.textHeight(15)) / 2, theme::TEXT_DIM, 15);
}

struct Hit {
  SDL_Rect r;
  int id = -1;
};

// ---------------------------------------------------------------- 顶屏
const std::vector<Card>& searchCardsRef(const App& app) {
  if (app.searchTab <= 0) return app.results;
  return app.searchOther[app.searchTab - 1];
}

bool searchActiveDone(const App& app) {
  return app.searchTab == 0 ? app.searchDone : app.searchOtherDone[app.searchTab - 1];
}

bool searchActiveLoading(const App& app) {
  return app.searchTab == 0 ? app.searchLoading : app.searchOtherLoading[app.searchTab - 1];
}

bool searchActiveError(const App& app) {
  return app.searchTab == 0 ? app.searchError : app.searchOtherError[app.searchTab - 1];
}

Card heroOf(const App& app) {
  if (app.page == Page::Live) {
    Card c = app.cur;
    const LiveStream& l = app.liveInfo;
    if (!l.title.empty()) c.title = l.title;
    if (!l.uname.empty()) c.up = l.uname;
    if (!l.face.empty()) c.face = l.face;
    if (!l.description.empty()) c.desc = l.description;
    else if (!l.area.empty()) c.desc = l.area;
    if (!l.cover.empty()) c.cover = l.cover;
    c.tname = "直播";
    c.play = l.online;
    c.meta = "直播中 · " + std::to_string(l.online) + " 人气";
    return c;
  }
  if (app.page == Page::Player) return app.cur;
  if (app.page == Page::History && !app.historyCards.empty()) {
    return app.historyCards[clampInt(app.histFocus, 0, (int)app.historyCards.size() - 1)];
  }
  if (app.page == Page::Favorites && !app.favCards.empty()) {
    return app.favCards[clampInt(app.favFocus, 0, (int)app.favCards.size() - 1)];
  }
  if (app.page == Page::Search) {
    const auto& list = searchCardsRef(app);
    if (!list.empty()) return list[clampInt(app.searchResultFocus, 0, (int)list.size() - 1)];
  }
  if (app.page == Page::Dynamic && !app.dyns.empty()) {
    const Dynamic& d = app.dyns[clampInt(app.dynFocus, 0, (int)app.dyns.size() - 1)];
    const Dynamic& src = d.orig ? *d.orig : d;
    Card c;
    c.bvid = src.bvid;
    c.title = !src.bvid.empty() && !src.title.empty() ? src.title
                                                      : (src.text.empty() ? src.title : src.text);
    c.up = d.user;
    c.meta = d.orig ? (d.kind + " · " + src.kind) : d.kind;
    c.tname = src.kind;
    c.face = d.face;
    c.desc = d.orig ? (d.text + (src.text.empty() ? "" : "\n//@" + src.user + "：" + src.text))
                    : (d.text.empty() ? d.title : d.text);
    c.cover = !src.images.empty() ? src.images.front().url : src.cover;
    return c;
  }
  if (app.page == Page::Home || app.page == Page::Settings) {
    const auto& list = app.homeCards[app.homeTab];
    if (!list.empty()) return list[clampInt(app.gridFocus, 0, (int)list.size() - 1)];
  }
  if (!app.homeCards[0].empty()) {
    return app.homeCards[0][clampInt(app.gridFocus, 0, (int)app.homeCards[0].size() - 1)];
  }
  return Card{};
}

SDL_Texture* pgcAvatarTexture(App& app) {
  const std::string path = app.paths.assets + "/icons/pgc_avatar.png";
  if (!fileReadable(path)) return nullptr;
  return app.canvas.image(path, "pgc-avatar", 96);
}

void drawSettingsTop(App& app) {
  Canvas& c = app.canvas;
  c.rect(SDL_Rect{0, 0, W, PANEL}, theme::SURFACE);
  c.circle(310, PANEL / 2, 190, theme::SURFACE2);
  if (SDL_Texture* tex = c.image(app.paths.assets + "/icon-300.png", "settings-top-icon", 300))
    c.drawImage(tex, SDL_Rect{160, PANEL / 2 - 150, 300, 300});
  c.text("Bilinana", 550, 210, theme::TEXT, 54);
  c.text("B 站 · 双屏 · 原生播放器", 552, 286, theme::TEXT_DIM, 26);
  c.text("上屏视频 · 下屏交互 · 双 1024×768", 552, 334, theme::TEXT_FAINT, 20);
  const char* chips[] = {"上屏视频", "下屏 UI", "双 1024×768"};
  int x = 552;
  for (auto* s : chips) {
    int w = c.measure(s, 18) + 28;
    c.roundRect(SDL_Rect{x, 396, w, 38}, 19, theme::SURFACE2);
    c.textCenter(s, x + w / 2, 396 + 10, theme::TEXT_DIM, 18);
    x += w + 12;
  }
  c.text("设置 · 账号 / 清晰度 / 弹幕 / 性能", 552, 486, theme::TEXT_FAINT, 18);
  c.hline(120, W - 120, PANEL - 48, theme::LINE);
  c.textCenter("PREVIEW · 设置", W / 2, PANEL - 36, theme::TEXT_FAINT, 16);
}

void drawTop(App& app) {
  Canvas& c = app.canvas;
  c.rect(SDL_Rect{0, 0, W, PANEL}, BLACK);
  if (app.page == Page::Settings) { drawSettingsTop(app); return; }

  if (app.page == Page::Live && !app.liveVideoStarted) {
    c.textCenter(app.liveError ? (app.liveErr.empty() ? "直播加载失败" : app.liveErr)
                               : "正在连接直播…",
                 W / 2, PANEL / 2 - 18, app.liveError ? theme::TEXT_DIM : theme::TEXT, 22);
    c.textCenter("B 返回", W / 2, PANEL / 2 + 26, theme::TEXT_FAINT, 15);
    return;
  }

  Card card = heroOf(app);

  // 背景：整块圆角封面（带不透明度）+ 暗色遮罩，封面就是上屏的“底”
  c.rect(SDL_Rect{0, 0, W, PANEL}, SDL_Color{5, 5, 8, 255});
  SDL_Rect bgRect{0, 0, W, PANEL};
  if (SDL_Texture* bg = bgTextureFor(app, card)) {
    // Qmunana-style frosted ground: 256x192 box blur (radius 9, 3 passes)
    // scaled back to 1024x768. The foreground cover stays sharp.
    c.drawImageCoverBlurred(bg, bgRect, 255);
  } else {
    c.gradientV(bgRect, theme::SURFACE2, theme::BG);
  }
  // Match Qmunana's scrim rather than stacking several flat dark overlays:
  // alpha 70 at the top, 180 at the bottom.
  c.gradientV(bgRect, theme::withAlpha(SDL_Color{6, 7, 10, 255}, 70),
              theme::withAlpha(SDL_Color{6, 7, 10, 255}, 180));

  // 品牌：使用 assets/icon-64.png（蓝色小电视 + 双屏）
  if (SDL_Texture* icon = c.image(app.paths.assets + "/icon-64.png", "app-icon", 64)) {
    c.drawImage(icon, SDL_Rect{40, 29, 34, 34});
  } else {
    c.roundRect(SDL_Rect{40, 30, 28, 28}, 8, theme::ACCENT);
    kit::iconPlay(c, 56, 44, 13, WHITE);
  }
  c.text("Bilinana", 82, 33, theme::TEXT, 20);

  // 只读标识
  SDL_Rect pill{W - 226, 28, 192, 32};
  c.roundRect(pill, 16, theme::withAlpha(BLACK, 120));
  c.circle(pill.x + 18, pill.y + 16, 4, theme::ACCENT);
  c.text("PREVIEW · 上屏预览", pill.x + 30, pill.y + 8, theme::TEXT_DIM, 14);

  if (card.title.empty()) {
    c.textCenter("正在加载…", 300, PANEL / 2 - 20, theme::TEXT_FAINT, 24);
    return;
  }

  // 左：封面
  int coverW = 600, coverH = 338;
  int coverX = 40, coverY = 200;
  if (SDL_Texture* cover = coverTextureFor(app, card, true)) {
    c.drawImageCover(cover, SDL_Rect{coverX, coverY, coverW, coverH});
  } else {
    drawCardCover(app, SDL_Rect{coverX, coverY, coverW, coverH}, card, true);
  }
  c.roundRectOutline(SDL_Rect{coverX, coverY, coverW, coverH}, 18, 1,
                     theme::withAlpha(WHITE, 55));
  if (!card.dur.empty()) {
    int bw = std::max(58, c.measure(card.dur, 16) + 22);
    SDL_Rect badge{coverX + coverW - bw - 16, coverY + coverH - 42, bw, 30};
    c.roundRect(badge, 8, theme::withAlpha(BLACK, 200));
    c.textCenter(card.dur, badge.x + bw / 2, badge.y + 6, WHITE, 16);
  }
  if (card.live) {
    SDL_Rect live{coverX + coverW - 82, coverY + 14, 66, 30};
    c.roundRect(live, 15, theme::ACCENT);
    c.textCenter("LIVE", live.x + 33, live.y + 6, WHITE, 15);
  }

  // 右：独立圆角信息卡
  SDL_Rect panel{660, 84, 330, 620};
  c.roundRect(panel, 20, theme::withAlpha(theme::SURFACE, 248));
  c.roundRectOutline(panel, 20, 1, theme::withAlpha(theme::LINE, 220));

  int ix = 688, iw = 280;
  int y = 112;
  c.circle(ix + 4, y + 9, 5, theme::ACCENT);
  c.text("已选择 · 即将播放", ix + 16, y, theme::ACCENT, 14);

  y += 30;
  int titleH = c.paragraph(card.title, ix, y, iw, 32, theme::TEXT, 24, 3);
  y += std::max(64, titleH) + 14;

  std::string stats;
  if (card.play > 0) stats += fmtCount(card.play) + (card.roomId > 0 ? "人气" : "播放");
  if (card.danmaku > 0) stats += (stats.empty() ? "" : " · ") + fmtCount(card.danmaku) + "弹幕";
  if (stats.empty()) stats = card.meta;
  c.text(stats, ix, y, theme::TEXT_DIM, 14);
  if (card.pubdate > 0) c.text(fmtDate(card.pubdate), ix, y + 23, theme::TEXT_FAINT, 13);

  y += 54;
  c.hline(ix, ix + iw, y, theme::withAlpha(theme::LINE, 200));
  y += 18;
  c.circle(ix + 17, y + 17, 17, theme::SURFACE3);
  SDL_Texture* topFace = card.pgc ? pgcAvatarTexture(app) : faceTextureFor(app, card);
  if (topFace) {
    c.drawImageCover(topFace, SDL_Rect{ix, y, 34, 34});
  } else {
    c.textCenter(card.up.empty() ? "?" : std::string(1, card.up[0]), ix + 17, y + 6, theme::TEXT, 16);
  }
  c.textEllipsis(card.up.empty() ? "未知 UP 主" : card.up, ix + 44, y + 2, 140, theme::TEXT, 16);
  c.text(card.pgc ? "番剧/影视" : "UP 主", ix + 44, y + 25, theme::TEXT_FAINT, 12);

  static const char* qlabels[] = {"1080P60", "1080P", "720P60", "480P", "4K", "自动"};
  std::string qbadge = app.quality >= 0 && app.quality < 6 ? qlabels[app.quality] : "720P60";
  int qw = c.measure(qbadge, 12) + 16;
  SDL_Rect qr{ix + iw - qw, y + 6, qw, 24};
  c.roundRect(qr, 6, theme::withAlpha(theme::SURFACE3, 220));
  c.textCenter(qbadge, qr.x + qw / 2, qr.y + 4, theme::TEXT_DIM, 12);

  y += 54;
  c.hline(ix, ix + iw, y, theme::withAlpha(theme::LINE, 200));
  y += 16;
  c.text("简介", ix, y, theme::TEXT_FAINT, 13);
  y += 22;
  std::string desc;
  const auto metaIt = app.meta.find(card.bvid);
  const bili::CardMeta* cm = (metaIt != app.meta.end() && metaIt->second.ok) ? &metaIt->second.data : nullptr;
  const bool metaLoading = metaIt != app.meta.end() && metaIt->second.loading;
  auto meaningful = [](const std::string& s) {
    for (unsigned char ch : s) {
      if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') continue;
      if (std::strchr("·.-—_~,，。!?！？;；:：、|/\\", ch)) continue;
      return true;
    }
    return false;
  };
  if (cm && meaningful(cm->desc)) {
    desc = cm->desc;
  } else if (cm) {
    desc = "暂无简介";
  } else if (card.roomId > 0) {
    desc = meaningful(card.desc) ? card.desc : "暂无简介";
  } else if (card.pgc) {
    // 番剧/影视简介以播放页“简介”tab 的 evaluate 为准；聚焦到不同番剧时用按 season 缓存的预览简介。
    const std::string ptarget = "pgc:" + std::to_string(card.seasonId);
    if (app.previewTarget == ptarget && !app.previewDesc.empty()) {
      desc = app.previewDesc;
    } else if (app.detail.pgc && app.detail.seasonId == card.seasonId &&
               meaningful(app.detail.desc)) {
      desc = app.detail.desc;
    } else if (app.previewTarget == ptarget && app.previewFetching) {
      desc = "简介加载中…";
    } else {
      desc = "简介加载中…";
    }
  } else if (app.page == Page::Player && meaningful(app.detail.desc)) {
    desc = app.detail.desc;  // 播放页详情已有简介，直接用，避免上屏常驻“加载中”
  } else if (meaningful(card.desc)) {
    desc = card.desc;  // feed 自带简介，先显示，meta 到了再替换
  } else if (metaLoading && app.now - metaIt->second.startedAt < 2.5) {
    desc = "简介加载中…";
  } else if (metaLoading) {
    desc = "暂无简介";
  } else if (metaIt != app.meta.end() && !metaIt->second.ok) {
    desc = "暂无简介";
  } else if (!app.detail.desc.empty() && card.aid > 0 && app.detail.aid == card.aid) {
    desc = app.detail.desc;
  } else if (app.page == Page::Player && app.detail.loaded) {
    desc = "暂无简介";
  } else {
    desc = "简介加载中…";
  }
  int descH = c.paragraph(desc, ix, y, iw, 21, theme::TEXT_DIM, 14, 5);

  // 分区标签 chips
  int chipY = y + descH + 10;
  int chipX = ix;
  auto chip = [&](const std::string& label) {
    int cw = c.measure(label, 12) + 20;
    if (chipX + cw > ix + iw) return;
    SDL_Rect r{chipX, chipY, cw, 24};
    c.roundRect(r, 6, theme::withAlpha(theme::SURFACE3, 220));
    c.textCenter(label, r.x + cw / 2, r.y + 4, theme::TEXT_DIM, 12);
    chipX += cw + 8;
  };
  if (!card.tname.empty()) chip(card.tname);
  if (cm && !cm->tags.empty()) {
    for (const std::string& tag : cm->tags) {
      if (tag.empty()) continue;
      chip(tag);
      if (chipX > ix + iw - 80) break;
    }
  }

  // 底部只读提示条
  SDL_Rect hintBar{ix - 12, 644, iw + 24, 48};
  c.roundRect(hintBar, 12, theme::withAlpha(theme::SURFACE2, 240));
  int by = 654;
  drawKeycap(c, ix, by, "A");
  int kw = std::max(30, c.measure("A", 15) + 16);
  c.text("开始播放", ix + kw + 8, by + 14 - c.textHeight(14) / 2, theme::TEXT_DIM, 14);
  int bx2 = ix + kw + 8 + c.measure("开始播放", 14) + 16;
  drawKeycap(c, bx2, by, "B");
  int bw2 = std::max(30, c.measure("B", 15) + 16);
  c.text("返回", bx2 + bw2 + 8, by + 14 - c.textHeight(14) / 2, theme::TEXT_DIM, 14);

  // 播放页：mpv 窗口尚未出首帧时，上屏保持 loading，避免黑屏/窗口闪跳。
  if (app.page == Page::Player && !app.vid.firstFrame) {
    c.rect(SDL_Rect{0, 0, W, PANEL}, SDL_Color{0, 0, 0, 120});
    if (!app.vidErr.empty()) {
      c.textCenter("播放失败", W / 2, PANEL / 2 - 44, theme::ERR, 26);
      c.textCenter(app.vidErr, W / 2, PANEL / 2 + 2, theme::TEXT_DIM, 18);
    } else {
      const double a = app.now * 4.0;
      const int cx = W / 2, cy = PANEL / 2 - 18, r = 26;
      for (int i = 0; i < 12; ++i) {
        double t0 = a + i * 6.2831853 / 12.0;
        double t1 = t0 + 6.2831853 / 12.0 * 0.62;
        c.line(cx + (int)(std::cos(t0) * r), cy + (int)(std::sin(t0) * r),
               cx + (int)(std::cos(t1) * r), cy + (int)(std::sin(t1) * r), 4,
               i < 4 ? theme::ACCENT : theme::withAlpha(theme::ACCENT, 70));
      }
      c.textCenter(app.playLoading ? "正在获取播放地址…" : "正在加载视频…", W / 2, PANEL / 2 + 26,
                   theme::TEXT, 22);
      c.textCenter("HDR / 4K 首帧会稍慢，请稍候", W / 2, PANEL / 2 + 62, theme::TEXT_FAINT, 15);
    }
  }
}

// ---------------------------------------------------------------- 左栏
const char* railLabel(int i) {
  static const char* labels[] = {"首页", "动态", "搜索", "历史", "收藏", "设置"};
  return labels[i];
}

Page railPage(int i) {
  switch (i) {
    case 0: return Page::Home;
    case 1: return Page::Dynamic;
    case 2: return Page::Search;
    case 3: return Page::History;
    case 4: return Page::Favorites;
    default: return Page::Settings;
  }
}

void drawRail(App& app) {
  Canvas& c = app.canvas;
  c.rect(SDL_Rect{0, PANEL, RAIL_W, PANEL}, theme::SURFACE);
  c.vline(RAIL_W - 1, PANEL, CANVAS_H - MODE_H, theme::LINE);

  const int cx = RAIL_W / 2;
  if (SDL_Texture* icon = c.image(app.paths.assets + "/icon-64.png", "rail-icon", 64)) {
    c.drawImage(icon, SDL_Rect{cx - 22, PANEL + 30, 44, 44});
  } else {
    c.circle(cx, PANEL + 52, 22, theme::ACCENT);
    kit::iconPlay(c, cx + 3, PANEL + 52, 20, WHITE);
  }

  for (int i = 0; i < 6; ++i) {
    int y = PANEL + 136 + i * 82;
    if (i == 5) y = CANVAS_H - MODE_H - 78;
    bool active = app.page == railPage(i);
    bool focused = app.zone == Zone::Rail && app.rail == i;
    if (focused) {
      // Same solid pink rounded highlight as the selected card.
      c.roundRect(SDL_Rect{8, y - 28, RAIL_W - 16, 76}, 16, theme::ACCENT);
    } else if (active) {
      c.roundRect(SDL_Rect{10, y - 28, RAIL_W - 20, 76}, 16, theme::SURFACE2);
      c.roundRect(SDL_Rect{8, y - 8, 4, 36}, 2, theme::ACCENT);
    }
    SDL_Color col = focused ? theme::SURFACE : (active ? theme::ACCENT : theme::TEXT_DIM);
    switch (i) {
      case 0: drawHomeIcon(c, cx, y, 26, col); break;
      case 1: {
        // 动态：B 站四叶纸风车（四个 42° 扇形描边，中心收拢）
        const double PI = 3.14159265358979;
        const double R = 10.8;
        auto pt = [&](double deg, double r) {
          double a = deg * PI / 180.0;
          return std::pair<int,int>{cx + (int)std::lround(std::cos(a) * r),
                                    y + (int)std::lround(std::sin(a) * r)};
        };
        for (int k = 0; k < 4; ++k) {
          double e = 270.0 + k * 90.0;   // 风叶外缘终点
          double s = e - 42.0;           // 风叶外缘起点
          auto p0 = pt(s, R);
          int lx = p0.first, ly = p0.second;
          for (int i = 1; i <= 8; ++i) {
            auto p = pt(s + (e - s) * i / 8.0, R);
            c.line(lx, ly, p.first, p.second, 2, col);
            lx = p.first; ly = p.second;
          }
          c.line(lx, ly, cx, y, 2, col);      // 外缘终点 → 圆心
          c.line(cx, y, p0.first, p0.second, 2, col);  // 圆心 → 外缘起点
        }
        break;
      }
      case 2: kit::iconSearch(c, cx, y, 26, col); break;
      case 3: {
        // 历史：圆环时钟 + 时针/分针
        c.circleOutline(cx, y, 9, 2, col);
        c.line(cx, y + 1, cx, y - 4, 2, col);
        c.line(cx, y + 1, cx + 4, y + 1, 2, col);
        c.circle(cx, y + 1, 1, col);
        break;
      }
      case 4: {
        // 收藏：圆角五角星 + 笑脸（预渲染 PNG，保持线条平滑）
        std::string sp = app.paths.assets + "/icons/star.png";
        if (SDL_Texture* t = c.image(sp, "rail_star", 26))
          c.drawImageTint(t, SDL_Rect{cx - 13, y - 13, 26, 26}, col);
        else
          kit::iconHeart(c, cx, y, 26, col, false);
        break;
      }
      default: kit::iconSettings(c, cx, y, 26, col); break;
    }
    c.textCenter(railLabel(i), cx, y + 24,
                 focused ? theme::SURFACE : (active ? theme::ACCENT : theme::TEXT_FAINT), 16);
  }
}

// ---------------------------------------------------------------- 页眉 / 底栏

void drawModeBar(App& app, const std::vector<std::pair<std::string, std::string>>& hints,
                 const std::string& right, int split = -1);

void drawBrowseModeBar(App& app) {
  switch (app.page) {
    case Page::Home:
      drawModeBar(app, {{"A", "播放"}, {"B", "返回"}, {"X", "刷新"}, {"Y", "搜索"},
                        {"L1/R1", "切换"}, {"START", "设置"}},
                  "BILINANA · 浏览");
      break;
    case Page::Search:
      drawModeBar(app, {{"A", "输入/选择"}, {"B", "返回"}, {"Y", "搜索"}, {"START", "设置"}},
                  "BILINANA · 搜索");
      break;
    case Page::History:
      drawModeBar(app, {{"A", "播放"}, {"B", "返回"}, {"Y", "搜索"}, {"START", "设置"}},
                  "BILINANA · 历史");
      break;
    case Page::Favorites:
      drawModeBar(app, {{"A", "播放"}, {"B", "返回"}, {"Y", "搜索"}, {"START", "设置"}},
                  "BILINANA · 收藏");
      break;
    case Page::Dynamic:
      drawModeBar(app, {{"D-PAD", "选动态 / 图片"}, {"A", "播放 / 看大图"}, {"B", "返回"},
                        {"SELECT", "展开评论"}, {"L2/R2", "楼中楼翻页"}},
                  "BILINANA · 动态");
      break;
    case Page::Profile:
      if (app.auth.logged())
        drawModeBar(app, {{"A", "进入"}, {"B", "返回"}, {"START", "设置"}}, "BILINANA · 我的");
      else
        drawModeBar(app, {{"A", "进入"}, {"B", "返回"}, {"Y", "登录"}, {"START", "设置"}},
                    "BILINANA · 我的");
      break;
    case Page::Settings:
      if (app.auth.logged())
        drawModeBar(app, {{"A", "切换"}, {"B", "返回"}, {"START", "退出"}}, "BILINANA · 设置");
      else
        drawModeBar(app, {{"A", "登录/切换"}, {"B", "返回"}, {"START", "退出"}},
                    "BILINANA · 设置");
      break;
    default: break;
  }
}

const char* pageTitle(Page p) {
  switch (p) {
    case Page::Home: return "首页";
    case Page::Search: return "搜索";
    case Page::History: return "历史记录";
    case Page::Favorites: return "我的收藏";
    case Page::Profile: return "我的";
    case Page::Dynamic: return "动态";
    case Page::Settings: return "设置";
    default: return "播放";
  }
}

void drawAppBar(App& app) {
  Canvas& c = app.canvas;
  c.rect(SDL_Rect{RAIL_W, PANEL, W - RAIL_W, APPBAR_H}, theme::BG);
  c.text(pageTitle(app.page), CONTENT_X, PANEL + 14, theme::TEXT, 34);

  std::string clock = nowClockString();
  int cw = c.measure(clock, 17);
  // Bottom-align the clock with the page title's glyph box, not its top.
  int titleTop = PANEL + 14;
  int clockTop = titleTop + c.textHeight(34) - c.textHeight(17);
  c.text(clock, W - PAD - cw, clockTop, theme::TEXT_DIM, 17);
  c.hline(RAIL_W, W, PANEL + APPBAR_H - 1, theme::LINE);
}

void drawDpadIcon(Canvas& c, int x, int y, int s, SDL_Color col) {
  int t = std::max(3, s / 4);
  c.rect(SDL_Rect{x + s / 2 - t / 2, y, t, s}, col);
  c.rect(SDL_Rect{x, y + s / 2 - t / 2, s, t}, col);
}

static long long sourceBitrate(const App& app) {
  long long v = app.page == Page::Live ? app.liveInfo.bitrate : app.playInfo.bandwidth;
  return v > 0 ? v : (long long)app.vid.bitrate;
}

void drawModeBar(App& app, const std::vector<std::pair<std::string, std::string>>& hints,
                 const std::string& right, int split) {
  Canvas& c = app.canvas;
  c.rect(SDL_Rect{0, MODE_Y, W, MODE_H}, theme::SURFACE);
  c.hline(0, W, MODE_Y, theme::LINE);
  if (split < 0 || split > static_cast<int>(hints.size())) split = static_cast<int>(hints.size());

  auto hintWidth = [&](const std::pair<std::string, std::string>& h) {
    int kw = h.first == "D-PAD" ? 22 : std::max(30, c.measure(h.first, 15) + 16);
    return kw + 8 + c.measure(h.second, 17) + 26;
  };
  // The hint label shares the keycap label's optical center, which itself is
  // centered with the actual TTF glyph height (not the 1.45x line box).
  const int keycapY = MODE_Y + (MODE_H - 28) / 2;
  const int keyCenter = keycapY + 14;  // center of the 28 px keycap
  const int hintTop = keyCenter - c.textHeight(17) / 2;
  auto drawHint = [&](const std::pair<std::string, std::string>& h, int x) {
    int kw = 0;
    if (h.first == "D-PAD") {
      drawDpadIcon(c, x + 2, MODE_Y + (MODE_H - 18) / 2, 18, theme::TEXT_DIM);
      kw = 22;
    } else {
      drawKeycap(c, x, keycapY, h.first);
      kw = std::max(30, c.measure(h.first, 15) + 16);
    }
    c.text(h.second, x + kw + 8, hintTop, theme::TEXT_DIM, 17);
    return x + kw + 8 + c.measure(h.second, 17) + 26;
  };

  // 左侧：操作键；右侧：右栏相关键，靠近右侧 PLAYER 标识。
  int x = app.page == Page::Player ? 36 : CONTENT_X;
  for (int i = 0; i < split; ++i) x = drawHint(hints[i], x);

  int rightW = 0;
  for (int i = split; i < static_cast<int>(hints.size()); ++i) rightW += hintWidth(hints[i]);
  int rightLabelW = right.empty() ? 0 : c.measure(right, 16) + 24;
  int rx = W - PAD - rightLabelW - rightW;
  if (split > 0 && rx < x + 24) rx = x + 24;
  for (int i = split; i < static_cast<int>(hints.size()); ++i) rx = drawHint(hints[i], rx);

  c.textRight(right, W - PAD, keyCenter - c.textHeight(16) / 2, theme::TEXT_FAINT, 16);
}

// ---------------------------------------------------------------- 卡片
void drawCard(App& app, const Card& card, int x, int y, bool focused) {
  Canvas& c = app.canvas;
  SDL_Rect r{x, y, CARD_W, CARD_H};
  // Selected card: a solid pink rounded mat under the card, so the whole
  // selection reads as one complete rounded rectangle instead of a thin
  // black/white/pink outline.
  if (focused) {
    SDL_Rect mat{r.x - 6, r.y - 6, r.w + 12, r.h + 12};
    c.roundRect(mat, 22, theme::ACCENT);
  }
  c.roundRect(r, 16, theme::SURFACE);
  SDL_Rect cover{x, y, CARD_W, COVER_H};
  drawCardCover(app, cover, card, false);

  if (card.live) {
    SDL_Rect b{x + 10, y + 10, 54, 26};
    c.roundRect(b, 13, theme::ACCENT);
    c.textCenter("直播", b.x + b.w / 2, b.y + 4, WHITE, 15);
  } else if (card.tab == 3 || card.tab == 4) {
    SDL_Rect b{x + 10, y + 10, 54, 26};
    c.roundRect(b, 13, theme::withAlpha(BLACK, 150));
    c.textCenter(card.tab == 3 ? "番剧" : "影视", b.x + b.w / 2, b.y + 4, WHITE, 15);
  }

  SDL_Rect dur{x + CARD_W - 12 - c.measure(card.dur, 15) - 16, y + COVER_H - 34,
               c.measure(card.dur, 15) + 16, 24};
  c.roundRect(dur, 12, theme::withAlpha(BLACK, 170));
  c.textCenter(card.dur, dur.x + dur.w / 2, dur.y + 3, WHITE, 15);

  c.paragraph(card.title, x + 12, y + COVER_H + 12, CARD_W - 24, LINE_H, theme::TEXT, 21, 2);
  c.textEllipsis(card.up + " · " + card.meta, x + 12, y + COVER_H + 12 + LINE_H * 2 + 2,
                 CARD_W - 24, theme::TEXT_FAINT, 16);
}

// ---------------------------------------------------------------- 首页
void drawHomeTabs(App& app) {
  Canvas& c = app.canvas;
  auto tabs = homeTabs();

  // 一级 tab
  c.rect(SDL_Rect{RAIL_W, PANEL + APPBAR_H, W - RAIL_W, TABS_H}, theme::BG);
  int tabW = CONTENT_W / static_cast<int>(tabs.size());
  for (size_t i = 0; i < tabs.size(); ++i) {
    int tx = CONTENT_X + static_cast<int>(i) * tabW;
    bool on = static_cast<int>(i) == app.homeTab;
    bool focused = app.zone == Zone::HomeTabs && app.homeTab == static_cast<int>(i);
    if (focused) {
      c.roundRect(SDL_Rect{tx + 6, PANEL + APPBAR_H + 6, tabW - 12, 42}, 12, theme::SURFACE2);
    }
    c.textCenter(tabs[i], tx + tabW / 2, PANEL + APPBAR_H + 15, on ? theme::ACCENT : theme::TEXT_DIM,
                 on ? 23 : 22);
    if (on) c.roundRect(SDL_Rect{tx + tabW / 2 - 18, PANEL + APPBAR_H + 43, 36, 4}, 2, theme::ACCENT);
  }

}

// ------------------------------------------------------------ 网格列表窗口
// 长列表不能整列铺进一张离屏纹理：3 列 × 300 条 ≈ 100 行 × 267px = 2.6 万像素高，
// RGBA 就要 90MB+；而且纹理边长一过 GL_MAX_TEXTURE_SIZE（Mali-G52 = 4096）
// SDL 分配 / glTexImage2D 会失败，RAM 与 GL 两份峰值叠起来直接闪退。
// 所以只渲染视野内的行（+2 行余量），滚动时换窗口，纹理高度恒定。
constexpr int ROW_H = CARD_H + GAP_Y;

struct GridWindow {
  int firstRow = 0;  // 纹理第 0 行对应的列表行号
  int y0 = 0;        // 纹理顶边在内容坐标系里的 y（= firstRow * ROW_H）
  int rows = 0;      // 纹理里装了几行
};

struct GridStripCache {
  SDL_Texture* tex = nullptr;
  int w = 0;
  int h = 0;
  std::string key;
};

static GridStripCache gHomeStrip, gSearchStrip, gFeedStrip;
// GLES 合成路径要用滚动量换算纹理偏移，这里记下当前卡片层窗口的原点。
static int gGridStripY0 = 0;

static void freeGridStrip(GridStripCache& cache) {
  if (cache.tex) SDL_DestroyTexture(cache.tex);
  cache = GridStripCache{};
}

static SDL_Texture* gridStripTexture(App& app, GridStripCache& cache, const std::string& tag,
                                     const std::vector<Card>& list, int focus, bool focusOwned,
                                     int scroll, int viewH, GridWindow& win) {
  Canvas& c = app.canvas;
  win = GridWindow{};
  if (list.empty()) {
    freeGridStrip(cache);
    gGridStripY0 = 0;
    app.glesCardsLayer = GlesLayer{};
    return nullptr;
  }
  const int total = static_cast<int>(list.size());
  const int rowsTotal = (total + COLS - 1) / COLS;
  // 视野内的行数 + 2 行余量：停在半行、或键盘把焦点推到边缘时都不会露白
  const int rowsWant = std::min(rowsTotal, (std::max(viewH, 1) + ROW_H - 1) / ROW_H + 2);
  const int firstRow = std::clamp(scroll / ROW_H, 0, std::max(0, rowsTotal - rowsWant));
  const int i0 = firstRow * COLS;
  const int i1 = std::min(total, (firstRow + rowsWant) * COLS);
  const int sw = CONTENT_W + 12;
  const int contentH = rowsWant * ROW_H + 12;
  win.firstRow = firstRow;
  win.y0 = firstRow * ROW_H;
  win.rows = rowsWant;
  gGridStripY0 = win.y0;

  std::string key = tag + "|" + std::to_string(focus) + "|" + (focusOwned ? "1" : "0") + "|" +
                    std::to_string(total) + "|" + std::to_string(firstRow) + "|" +
                    std::to_string(rowsWant);
  // 只对窗口内的卡片算 key：整列几百张每帧拼字符串 + stat 每个封面文件太贵
  for (int i = i0; i < i1; ++i) {
    const Card& card = list[static_cast<size_t>(i)];
    key += "|" + card.bvid + "|" + card.cover + "|" + card.title + "|" + card.up + "|" +
           card.meta + "|" + std::to_string(card.play) + "|" + std::to_string(card.danmaku) +
           "|" + card.face + "|" + card.desc;
    if (!card.cover.empty() &&
        fileReadable(coverVariantPath(app.paths, card.cover, 480, 270))) key += "|R";
  }

#ifdef BILIRGDS_STRESS
  if (getenv("BILIRGDS_STRESS_CARDS")) {
    static int dbg = 0;
    if (dbg++ < 6)
      fprintf(stderr, "strip %s: total=%d rows=%d firstRow=%d texH=%d scroll=%d\n", tag.c_str(),
              total, rowsWant, firstRow, contentH, scroll);
  }
#endif
  bool fresh = false;
  if (!cache.tex || cache.w != sw || cache.h != contentH) {
    if (cache.tex) SDL_DestroyTexture(cache.tex);
    cache.tex = SDL_CreateTexture(c.renderer(), SDL_PIXELFORMAT_ARGB8888,
                                  SDL_TEXTUREACCESS_TARGET, sw, contentH);
    cache.w = sw;
    cache.h = contentH;
    cache.key.clear();
    if (!cache.tex) return nullptr;
    fresh = true;
  }
  if (!fresh && key == cache.key) return cache.tex;

  SDL_Texture* prev = SDL_GetRenderTarget(c.renderer());
  SDL_RenderSetClipRect(c.renderer(), nullptr);
  SDL_SetRenderTarget(c.renderer(), cache.tex);
  SDL_SetRenderDrawBlendMode(c.renderer(), SDL_BLENDMODE_NONE);
  SDL_SetRenderDrawColor(c.renderer(), theme::BG.r, theme::BG.g, theme::BG.b, 255);
  SDL_RenderClear(c.renderer());
  SDL_SetRenderDrawBlendMode(c.renderer(), SDL_BLENDMODE_BLEND);
  for (int i = i0; i < i1; ++i) {
    int row = i / COLS - firstRow, col = i % COLS;
    drawCard(app, list[static_cast<size_t>(i)], 6 + col * (CARD_W + GAP_X), 6 + row * ROW_H,
             focusOwned && focus == i);
  }
  SDL_SetRenderTarget(c.renderer(), prev);
  SDL_SetTextureBlendMode(cache.tex, SDL_BLENDMODE_NONE);
  if (getenv("BILIRGDS_GLES_LAYERS") || getenv("BILIRGDS_GLES_COMPOSITE"))
    readTextureLayer(c, cache.tex, sw, contentH, app.glesCardsLayer);
  cache.key = key;
  return cache.tex;
}


void drawHome(App& app) {
  Canvas& c = app.canvas;
  drawHomeTabs(app);

  const auto& list = app.homeCards[app.homeTab];
  if (list.empty()) {
    if (app.homeLoading[app.homeTab]) {
      c.textCenter("正在加载…", W / 2, HOME_TOP + 120, theme::TEXT_DIM, 24);
    } else if (app.homeError[app.homeTab]) {
      c.textCenter("加载失败", W / 2, HOME_TOP + 96, theme::TEXT, 26);
      c.paragraph(app.homeErr[app.homeTab], CONTENT_X + 120, HOME_TOP + 140, CONTENT_W - 240, 28,
                  theme::TEXT_FAINT, 19, 2);
      c.textCenter("按 A 重试", W / 2, HOME_TOP + 220, theme::ACCENT, 21);
    }
    return;
  }
  GridWindow win;
  SDL_Texture* strip = gridStripTexture(app, gHomeStrip, "home", list,
                                        app.zone == Zone::Grid ? app.gridFocus : -1,
                                        app.zone == Zone::Grid, app.gridScroll,
                                        BOTTOM - HOME_TOP, win);
  int stripW = CONTENT_W + 12;
  int stripH = 0;
  if (strip) SDL_QueryTexture(strip, nullptr, nullptr, nullptr, &stripH);
  c.setClip(SDL_Rect{RAIL_W, HOME_TOP - 6, W - RAIL_W, BOTTOM - HOME_TOP + 6});
  if (strip) {
    int viewH = BOTTOM - HOME_TOP;
    int srcY = std::clamp(app.gridScroll - win.y0, 0, std::max(0, stripH - 1));
    int h = std::min(viewH, stripH - srcY);
    if (h > 0) {
      SDL_Rect src{0, srcY, stripW, h};
      SDL_Rect dst{CONTENT_X - 6, HOME_TOP - 6, stripW, h};
      SDL_RenderCopy(c.renderer(), strip, &src, &dst);
    }
  }
  if (app.feedLoadingMore[app.homeTab]) {
    SDL_Rect pill{W / 2 - 70, BOTTOM - 46, 140, 34};
    c.roundRect(pill, 17, theme::withAlpha(theme::BG, 220));
    c.textCenter("加载更多…", W / 2, pill.y + 8, theme::TEXT_DIM, 17);
  }
  c.clearClip();
}

// ---------------------------------------------------------------- 搜索
std::vector<SDL_Rect> hotChipRects(App& app) {
  std::vector<SDL_Rect> out;
  int x = CONTENT_X;
  int y = PANEL + APPBAR_H + 140;
  for (const auto& w : hotWords()) {
    int cw = app.canvas.measure(w, 19) + 34;
    if (x + cw > W - PAD) {
      x = CONTENT_X;
      y += 54;
    }
    out.push_back(SDL_Rect{x, y, cw, 42});
    x += cw + 12;
  }
  return out;
}

void drawSearchChrome(App& app) {
  Canvas& c = app.canvas;
  SDL_Rect box{CONTENT_X, PANEL + APPBAR_H + 18, CONTENT_W, 62};
  c.roundRect(box, 31, theme::SURFACE2);
  c.roundRectOutline(box, 31, 1, theme::LINE);
  kit::iconSearch(c, box.x + 30, box.y + 31, 22, theme::TEXT_DIM);
  std::string shown = app.query.empty() ? "搜索视频、UP 主、番剧、直播" : app.query;
  c.textEllipsis(shown, box.x + 52, box.y + 18, box.w - 120,
                 app.query.empty() ? theme::TEXT_FAINT : theme::TEXT, 22);
  c.textRight("Y", box.x + box.w - 24, box.y + 19, theme::TEXT_FAINT, 18);
  if (app.zone == Zone::SearchBox) focusRing(c, box, 31);
  if (!app.searchDone) return;

  static const char* tabs[] = {"视频", "UP主", "番剧影视", "直播"};
  const int ty = PANEL + APPBAR_H + 92;
  const int tw = (CONTENT_W - 12) / 4;
  for (int i = 0; i < 4; ++i) {
    SDL_Rect r{CONTENT_X + i * (tw + 4), ty, tw, 38};
    bool on = app.searchTab == i;
    c.roundRect(r, 12, on ? theme::SURFACE3 : theme::SURFACE);
    if (on) c.roundRectOutline(r, 12, 1, theme::ACCENT);
    c.textCenter(tabs[i], r.x + r.w / 2, r.y + 9, on ? theme::ACCENT : theme::TEXT_DIM, 18);
  }
  const auto& list = searchCardsRef(app);
  c.text("搜索结果 · " + std::to_string(list.size()), CONTENT_X, ty + 50,
         theme::TEXT_DIM, 18);
}

void drawSearch(App& app) {
  Canvas& c = app.canvas;
  drawSearchChrome(app);
  if (!app.searchDone) {
    int y = PANEL + APPBAR_H + 96;
    c.text("热门搜索", CONTENT_X, y, theme::TEXT_DIM, 19);
    auto chips = hotChipRects(app);
    for (size_t i = 0; i < chips.size(); ++i) {
      bool focused = app.zone == Zone::SearchChips && app.searchChip == static_cast<int>(i);
      c.roundRect(chips[i], 21, focused ? theme::SURFACE3 : theme::SURFACE);
      c.roundRectOutline(chips[i], 21, 1, focused ? theme::ACCENT : theme::LINE);
      c.textCenter(hotWords()[i], chips[i].x + chips[i].w / 2, chips[i].y + 9,
                   focused ? theme::ACCENT : theme::TEXT_DIM, 19);
    }
    int afterChips = chips.empty() ? y + 50 : chips.back().y + 62;
    c.text("搜索历史", CONTENT_X, afterChips + 6, theme::TEXT_DIM, 19);
    int ry = afterChips + 40;
    for (size_t i = 0; i < searchHistory().size(); ++i) {
      c.text("·  " + searchHistory()[i], CONTENT_X + 4, ry + static_cast<int>(i) * 42,
             theme::TEXT_FAINT, 19);
    }
    c.text("按 A 输入关键词，或选一个热门词开始", CONTENT_X, BOTTOM - 70, theme::TEXT_FAINT, 18);
    return;
  }

  const auto& list = searchCardsRef(app);
  const bool loading = searchActiveLoading(app);
  const bool error = searchActiveError(app);
  const std::string err = app.searchTab == 0 ? app.searchErr : app.searchOtherErr[app.searchTab - 1];
  const int afterTabs = PANEL + APPBAR_H + 92 + 50;
  if (loading && list.empty()) {
    c.textCenter("正在搜索…", W / 2, afterTabs + 120, theme::TEXT_DIM, 24);
    return;
  }
  if (error && list.empty()) {
    c.textCenter("搜索失败", W / 2, afterTabs + 96, theme::TEXT, 26);
    c.paragraph(err, CONTENT_X + 100, afterTabs + 140, CONTENT_W - 200, 28,
                theme::TEXT_FAINT, 19, 2);
    c.textCenter("按 A 重试", W / 2, afterTabs + 220, theme::ACCENT, 21);
    return;
  }
  int gridTop = afterTabs + 36;
  GridWindow win;
  SDL_Texture* strip = gridStripTexture(app, gSearchStrip,
                                        "search:" + std::to_string(app.searchTab), list,
                                        app.zone == Zone::SearchResults ? app.searchResultFocus : -1,
                                        app.zone == Zone::SearchResults, app.searchResultScroll,
                                        BOTTOM - gridTop, win);
  int stripW = CONTENT_W + 12;
  int stripH = 0;
  if (strip) SDL_QueryTexture(strip, nullptr, nullptr, nullptr, &stripH);
  c.setClip(SDL_Rect{RAIL_W, gridTop - 6, W - RAIL_W, BOTTOM - gridTop + 6});
  if (strip) {
    int viewH = BOTTOM - gridTop;
    int srcY = std::clamp(app.searchResultScroll - win.y0, 0, std::max(0, stripH - 1));
    int h = std::min(viewH, stripH - srcY);
    if (h > 0) {
      SDL_Rect src{0, srcY, stripW, h};
      SDL_Rect dst{CONTENT_X - 6, gridTop - 6, stripW, h};
      SDL_RenderCopy(c.renderer(), strip, &src, &dst);
    }
  }
  c.clearClip();
  if (list.empty() && !loading) {
    c.textCenter(app.searchTab == 1 ? "没有找到 UP 主" : app.searchTab == 2 ? "没有找到番剧/影视" : "没有找到直播",
                 W / 2, afterTabs + 120, theme::TEXT_FAINT, 20);
  }
}

// ---------------------------------------------------------------- 历史 / 收藏
void drawFeedPage(App& app, const std::vector<Card>& list, int focus, int scroll,
                  const std::string& emptyMsg) {
  Canvas& c = app.canvas;
  const char* tag = app.page == Page::History ? "history" : "favorites";
  GridWindow win;
  SDL_Texture* strip = gridStripTexture(app, gFeedStrip, tag, list, focus,
                                        app.zone == Zone::Grid, scroll, BOTTOM - HOME_TOP, win);
  int stripW = CONTENT_W + 12;
  int stripH = 0;
  if (strip) SDL_QueryTexture(strip, nullptr, nullptr, nullptr, &stripH);
  c.setClip(SDL_Rect{RAIL_W, HOME_TOP - 6, W - RAIL_W, BOTTOM - HOME_TOP + 6});
  if (strip) {
    int viewH = BOTTOM - HOME_TOP;
    int srcY = std::clamp(scroll - win.y0, 0, std::max(0, stripH - 1));
    int h = std::min(viewH, stripH - srcY);
    if (h > 0) {
      SDL_Rect src{0, srcY, stripW, h};
      SDL_Rect dst{CONTENT_X - 6, HOME_TOP - 6, stripW, h};
      SDL_RenderCopy(c.renderer(), strip, &src, &dst);
    }
  }
  bool more = app.page == Page::History ? app.historyLoadingMore : app.favLoadingMore;
  if (more) {
    SDL_Rect pill{W / 2 - 70, BOTTOM - 46, 140, 34};
    c.roundRect(pill, 17, theme::withAlpha(theme::BG, 220));
    c.textCenter("加载更多…", W / 2, pill.y + 8, theme::TEXT_DIM, 17);
  }
  c.clearClip();
  if (list.empty()) {
    c.textCenter(emptyMsg.empty() ? "这里还没有内容" : emptyMsg, W / 2, PANEL + 300,
                 theme::TEXT_FAINT, 24);
  }
}

// ---------------------------------------------------------------- 我的
const char* profileLabel(int i) {
  static const char* labels[] = {"历史记录", "我的收藏", "设置"};
  return labels[i];
}

void drawProfile(App& app) {
  Canvas& c = app.canvas;
  SDL_Rect head{CONTENT_X, PANEL + APPBAR_H + 18, CONTENT_W, 170};
  c.roundRect(head, 20, theme::SURFACE);
  c.circle(head.x + 72, head.y + 66, 42, theme::SURFACE3);
  {
    Card avatar;
    avatar.face = app.me.face;
    SDL_Texture* face = faceTextureFor(app, avatar);
    if (face) c.drawImageCover(face, SDL_Rect{head.x + 30, head.y + 24, 84, 84});
    else kit::iconUser(c, head.x + 72, head.y + 66, 44, theme::TEXT_DIM);
  }
  if (app.me.logged) {
    c.text(app.me.name, head.x + 138, head.y + 24, theme::TEXT, 30);
    c.text("Lv" + std::to_string(app.me.level) + "  ·  " +
               (app.me.sign.empty() ? "B 站用户" : app.me.sign),
           head.x + 138, head.y + 70, theme::TEXT_FAINT, 18);
  } else {
    c.text("未登录", head.x + 138, head.y + 28, theme::TEXT, 30);
    c.text("登录后可同步收藏、历史与弹幕设置", head.x + 138, head.y + 72, theme::TEXT_FAINT, 18);
    SDL_Rect btn{head.x + 138, head.y + 108, 132, 42};
    bool btnFocus = app.zone == Zone::ProfileRows && app.profileRow == -1;
    c.roundRect(btn, 21, theme::ACCENT);
    if (btnFocus) focusRing(c, btn, 21);
    c.textCenter("扫码登录", btn.x + btn.w / 2, btn.y + 11, WHITE, 20);
  }

  long long stats[3] = {app.me.following, app.me.follower, app.me.likes};
  const char* names[3] = {"关注", "粉丝", "获赞"};
  for (int i = 0; i < 3; ++i) {
    int sx = head.x + head.w - 300 + i * 100;
    c.textCenter(fmtCount(stats[i]), sx, head.y + 50, theme::TEXT, 28);
    c.textCenter(names[i], sx, head.y + 92, theme::TEXT_FAINT, 17);
  }

  int y = head.y + head.h + 24;
  for (int i = 0; i < 3; ++i) {
    SDL_Rect r{CONTENT_X, y + i * 76, CONTENT_W, 66};
    bool focused = app.zone == Zone::ProfileRows && app.profileRow == i;
    c.roundRect(r, 16, focused ? theme::SURFACE2 : theme::SURFACE);
    if (focused) focusRing(c, r, 16);
    kit::iconDisc(c, r.x + 32, r.y + 33, 22, theme::TEXT_DIM);
    c.text(profileLabel(i), r.x + 58, r.y + 20, theme::TEXT, 21);
    c.textRight("›", r.x + r.w - 26, r.y + 14, theme::TEXT_FAINT, 26);
  }
}

// ---------------------------------------------------------------- 登录浮层
void drawLogin(App& app) {
  Canvas& c = app.canvas;
  c.rect(SDL_Rect{0, PANEL, W, PANEL}, theme::BG);
  SDL_Rect card{192, PANEL + 96, 640, 700};
  c.roundRect(card, 26, theme::SURFACE);
  c.roundRectOutline(card, 26, 1, theme::LINE);
  c.text("扫码登录", card.x + 40, card.y + 34, theme::TEXT, 32);
  c.text("登录后可同步历史、收藏与追番", card.x + 40, card.y + 82, theme::TEXT_FAINT, 18);

  if (app.loginState == 2 || app.loginState == 3) {
    int qsize = 360;
    int qx = card.x + (card.w - qsize) / 2;
    int qy = card.y + 130;
    c.rect(SDL_Rect{qx - 12, qy - 12, qsize + 24, qsize + 24}, WHITE);
    if (!app.qr.url.empty()) {
      auto qr = qrcodegen::QrCode::encodeText(app.qr.url.c_str(),
                                              qrcodegen::QrCode::Ecc::MEDIUM);
      int n = qr.getSize();
      int cell = qsize / n;
      int off = (qsize - cell * n) / 2;
      for (int yy = 0; yy < n; ++yy)
        for (int xx = 0; xx < n; ++xx)
          if (qr.getModule(xx, yy))
            c.rect(SDL_Rect{qx + off + xx * cell, qy + off + yy * cell, cell, cell},
                   theme::BG);
    }
    c.textCenter(app.loginMsg, card.x + card.w / 2, qy + qsize + 34,
                 app.loginState == 3 ? theme::ACCENT : theme::TEXT_DIM, 21);
    c.textCenter("二维码 2 分钟内有效 · B 关闭", card.x + card.w / 2, card.y + card.h - 46,
                 theme::TEXT_FAINT, 17);
  } else if (app.loginState == 1) {
    c.textCenter("正在获取二维码…", card.x + card.w / 2, card.y + 300, theme::TEXT_DIM, 24);
  } else {
    c.textCenter(app.loginMsg.empty() ? "登录失败" : app.loginMsg, card.x + card.w / 2,
                 card.y + 260, theme::TEXT, 26);
    if (!app.loginErr.empty())
      c.paragraph(app.loginErr, card.x + 80, card.y + 310, card.w - 160, 30,
                  theme::TEXT_FAINT, 19, 2);
    c.textCenter(app.loginState == 5 ? "按 A 重新获取" : "按 B 关闭", card.x + card.w / 2,
                 card.y + 420, theme::ACCENT, 21);
  }
}



// ---------------------------------------------------------------- 设置
struct SettingRow {
  const char* label;
  std::string value;
  bool toggle;
};

std::string appVersion(App& app) {
  static std::string root;
  static std::string version;
  if (root != app.paths.root) {
    root = app.paths.root;
    version = "dev";
    std::string path = root + "/VERSION";
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
      char buf[64] = {0};
      if (std::fgets(buf, sizeof buf, f)) {
        std::string v(buf);
        while (!v.empty() && (v.back() == '\n' || v.back() == '\r' || v.back() == ' '))
          v.pop_back();
        if (!v.empty()) version = v;
      }
      std::fclose(f);
    }
  }
  return version;
}

std::vector<SettingRow> settingRows(App& app) {
  static const char* qualities[] = {"1080P60", "1080P", "720P60", "480P", "4K", "自动"};
  int qIndex = app.defaultQuality;
  if (qIndex < 0 || qIndex > 5) qIndex = 2;
  char area[16];
  std::snprintf(area, sizeof(area), "%d%%", app.danmakuArea);
  const char* liveName = app.liveQn == 250 ? "超清 720P" : app.liveQn == 400 ? "蓝光 1080P" : "原画 1080P+";
  return {
      {"硬件解码", "自动（HEVC 优先 / 4K 硬解）", false},
      {"默认清晰度", qualities[qIndex], false},
      {"直播默认清晰度", liveName, false},
      {"性能角标", app.showStats ? "开" : "关", true},
      {"弹幕", app.danmaku ? "开" : "关", true},
      {"弹幕透明度", "80%", false},
      {"弹幕区域", area, false},
      {"播放器内核", "内置 libmpv（rkmpp 零拷贝）", false},
      {"封面缓存", "1800 张 / 120 MB", false},
      {"关于 Bilinana", appVersion(app) + " · 双屏版", false},
  };
}

void drawSettingsAccount(App& app, const SDL_Rect& r) {
  Canvas& c = app.canvas;
  c.roundRect(r, 18, theme::SURFACE);
  Card avatar;
  avatar.face = app.me.face;
  SDL_Texture* face = app.me.logged ? faceTextureFor(app, avatar) : nullptr;
  if (face) c.drawImageCover(face, SDL_Rect{r.x + 20, r.y + 23, 72, 72});
  else kit::iconUser(c, r.x + 56, r.y + 59, 44, theme::TEXT_DIM);

  if (app.me.logged) {
    c.textEllipsis(app.me.name, r.x + 120, r.y + 32, r.w - 420, theme::TEXT, 24);
    c.textEllipsis("Lv" + std::to_string(app.me.level) + " · " +
                       (app.me.sign.empty() ? "B 站用户" : app.me.sign),
                   r.x + 120, r.y + 68, r.w - 420, theme::TEXT_FAINT, 15);
    long long stats[3] = {app.me.following, app.me.follower, app.me.likes};
    const char* names[3] = {"关注", "粉丝", "获赞"};
    for (int i = 0; i < 3; ++i) {
      int sx = r.x + r.w - 300 + i * 96;
      c.textCenter(fmtCount(stats[i]), sx, r.y + 32, theme::TEXT, 22);
      c.textCenter(names[i], sx, r.y + 66, theme::TEXT_FAINT, 14);
    }
  } else {
    c.text("未登录", r.x + 100, r.y + 22, theme::TEXT, 24);
    c.text("扫码登录后可同步历史与收藏", r.x + 100, r.y + 58, theme::TEXT_FAINT, 15);
    SDL_Rect btn{r.x + r.w - 160, r.y + 40, 136, 38};
    c.roundRect(btn, 19, theme::ACCENT);
    c.textCenter("扫码登录", btn.x + btn.w / 2, btn.y + 9, WHITE, 18);
    if (app.zone == Zone::SettingsProfile) focusRing(c, btn, 19);
  }
  if (app.zone == Zone::SettingsProfile && app.me.logged) focusRing(c, r, 18);
}

void drawSettings(App& app) {
  Canvas& c = app.canvas;
  auto rows = settingRows(app);
  SDL_Rect acct{CONTENT_X, PANEL + APPBAR_H + 16, CONTENT_W, 118};
  drawSettingsAccount(app, acct);
  int y = acct.y + acct.h + 12;
  for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
    SDL_Rect r{CONTENT_X, y + i * 44, CONTENT_W, 38};
    bool focused = app.zone == Zone::SettingsRows && app.settingsRow == i;
    c.roundRect(r, 14, focused ? theme::SURFACE2 : theme::SURFACE);
    if (focused) focusRing(c, r, 14);
    c.text(rows[i].label, r.x + 22, r.y + 8, theme::TEXT, 18);
    bool swrow = (i == 3 || i == 4);
    if (swrow) {
      bool on = i == 3 ? app.showStats : app.danmaku;
      SDL_Rect sw{r.x + r.w - 96, r.y + 4, 64, 30};
      c.roundRect(sw, 15, on ? theme::ACCENT : theme::SURFACE3);
      c.circle(on ? sw.x + 45 : sw.x + 19, sw.y + 15, 12, WHITE);
      c.text(rows[i].value, r.x + r.w - 132, r.y + 9, theme::TEXT_DIM, 16);
    } else {
      c.textRight(rows[i].value, r.x + r.w - 22, r.y + 9, theme::TEXT_DIM, 16);
    }
  }
  c.text("策略：HEVC 优先；4K/1080P60 走 rkmpp 零拷贝，可能掉帧。", CONTENT_X,
         y + static_cast<int>(rows.size()) * 44 + 4, theme::TEXT_FAINT, 15);
}

// ---------------------------------------------------------------- 关于
// 作者公开信息写死，保证 release 包不携带任何鉴权文件；关注接口使用用户自己的登录态。
struct AboutPerson {
  long long mid;
  const char* name;
  const char* role;
  const char* face;
};

constexpr AboutPerson kAboutPeople[4] = {
    {368699522, "摸鱼王Pisce", "原作者",
     "https://i2.hdslb.com/bfs/face/31365fe8b7263eeadbc234b94c07782b61738536.jpg"},
    {663052, "Majirefy", "修改 · 适配",
     "https://i1.hdslb.com/bfs/face/455d3653e29cce832d5d7c9eae2480771fdb058a.jpg"},
    {63650, "知喵~", "底层支持",
     "https://i2.hdslb.com/bfs/face/f165eee46ec6200a6b205248244431a63a589411.gif@96w_96h.png"},
    {181115251, "Augix频道", "频道支持",
     "https://i1.hdslb.com/bfs/face/5ce74265b1df97adac7c168990b2ce52fafafd54.png"},
};

constexpr const char* kRepoUrl = "github.com/Majirefy/Bilinana";
constexpr const char* kOriginalRepoUrl = "github.com/pisce188/Bili-RG-DS-Plus";

void openAbout(App& app) {
  app.showAbout = true;
  app.aboutErr.clear();
  ++app.aboutGen;
  const int gen = app.aboutGen;
  for (int i = 0; i < 4; ++i) {
    app.aboutFollowed[i] = false;
    app.aboutFollowLoading[i] = false;
  }
  if (!app.auth.logged()) { app.dirty = true; return; }
  const bili::Auth auth = app.auth;
  for (int i = 0; i < 4; ++i) {
    const long long mid = kAboutPeople[i].mid;
    app.tasks.post([&app, auth, gen, i, mid] {
      bool following = false;
      std::string err;
      bool ok = fetchUserRelation(auth, mid, following, err);
      app.tasks.postMain([&app, gen, i, ok, following, err]() mutable {
        if (gen != app.aboutGen || !app.showAbout) return;
        if (ok) app.aboutFollowed[i] = following;
        else if (!err.empty()) app.aboutErr = err;
        app.dirty = true;
      });
    });
  }
}

void toggleAuthorFollow(App& app, int idx) {
  if (idx < 0 || idx >= 4) return;
  if (!app.auth.logged()) {
    app.notify("请先登录");
    return;
  }
  if (app.aboutFollowed[idx] || app.aboutFollowLoading[idx]) return;
  const long long mid = kAboutPeople[idx].mid;
  const std::string name = kAboutPeople[idx].name;
  app.aboutFollowLoading[idx] = true;
  ++app.aboutGen;
  const int gen = app.aboutGen;
  const bili::Auth auth = app.auth;
  app.tasks.post([&app, auth, gen, idx, mid, name] {
    std::string err;
    bool ok = modifyFollow(auth, mid, true, err);
    app.tasks.postMain([&app, gen, idx, ok, name, err]() mutable {
      if (gen != app.aboutGen || !app.showAbout) return;
      app.aboutFollowLoading[idx] = false;
      if (ok) {
        app.aboutFollowed[idx] = true;
        app.notify("已关注 " + name);
      } else {
        app.aboutErr = err;
        app.notify("关注失败：" + err);
      }
      app.dirty = true;
    });
  });
}

void drawAboutDialog(App& app) {
  Canvas& c = app.canvas;
  c.rect(SDL_Rect{0, PANEL, W, PANEL}, SDL_Color{0, 0, 0, 180});
  SDL_Rect d{92, PANEL + 48, 840, 656};
  c.roundRect(d, 22, theme::SURFACE);
  c.roundRectOutline(d, 22, 1, theme::LINE);
  c.text("关于 Bilinana", d.x + 32, d.y + 24, theme::TEXT, 26);
  c.textRight("×", d.x + d.w - 30, d.y + 20, theme::TEXT_DIM, 30);

  int y = d.y + 78;
  c.text("这是一个开源项目。", d.x + 32, y, theme::TEXT, 20);
  c.text("专为 RG DS Plus / BananaOS 适配的双屏哔哩哔哩客户端。", d.x + 32, y + 32,
         theme::TEXT_DIM, 17);
  y += 72;
  c.text("原 GitHub", d.x + 32, y, theme::TEXT_FAINT, 15);
  c.textEllipsis(kOriginalRepoUrl, d.x + 140, y, d.w - 180, theme::TEXT, 16);
  y += 26;
  c.text("新 GitHub", d.x + 32, y, theme::TEXT_FAINT, 15);
  c.textEllipsis(kRepoUrl, d.x + 140, y, d.w - 180, theme::TEXT, 16);
  y += 42;
  c.hline(d.x + 32, d.x + d.w - 32, y, theme::LINE);

  const int rowY[2] = {y + 30, y + 214};
  const int colX[2] = {d.x + 46, d.x + 450};
  for (int i = 0; i < 4; ++i) {
    int col = i % 2 ? 1 : 0;
    int row = i / 2;
    int px = colX[col], py = rowY[row];
    const AboutPerson& p = kAboutPeople[i];

    Card person;
    person.face = p.face;
    SDL_Texture* face = faceTextureFor(app, person);
    if (face) {
      c.drawImageCover(face, SDL_Rect{px, py, 72, 72});
    } else {
      kit::iconUser(c, px + 36, py + 36, 44, theme::TEXT_DIM);
    }
    c.text(p.role, px + 92, py + 1, theme::TEXT_FAINT, 14);
    c.text(p.name, px + 92, py + 22, theme::TEXT, 21);

    SDL_Rect btn{px + 92, py + 54, 126, 34};
    app.aboutFollowRects[i] = btn;
    bool disabled = app.aboutFollowed[i] || app.aboutFollowLoading[i];
    c.roundRect(btn, 17, disabled ? theme::SURFACE3 : theme::ACCENT);
    c.textCenter(app.aboutFollowLoading[i] ? "关注中…" : app.aboutFollowed[i] ? "已关注" : "关注",
                 btn.x + btn.w / 2, btn.y + (34 - c.lineHeight(17)) / 2,
                 disabled ? theme::TEXT_DIM : WHITE, 17);
  }

  if (!app.auth.logged()) {
    c.text("登录后可点击关注", d.x + 32, d.y + d.h - 34, theme::TEXT_FAINT, 14);
  }
  if (!app.aboutErr.empty()) {
    c.textEllipsis(app.aboutErr, d.x + 180, d.y + d.h - 34, d.w - 220, theme::ERR, 13);
  }
}

// ---------------------------------------------------------------- 播放控制台
void drawDpadIcon(Canvas& c, int x, int y, int s, SDL_Color col);

// 实测（2026-11-26，RG DS Plus）：
// 720P60 rkmpp-copy 约 50fps、1080P30 rkmpp-copy 约 29fps，1.5x 起明显丢帧；
// 1080P60 软解约 74fps，1.25x 起边界，1.5x 丢帧严重；480P 可撑满 2x。
double maxRateForQuality(int quality) {
  if (quality == 3) return 2.0;
  if (quality == 5) return 2.0;   // 自动：以实际流为准
  if (quality == 4) return 1.0;   // 4K 1x 已可能掉帧
  if (quality == 0) return 1.25;
  return 1.0;
}

// 按当前实际片源（分辨率/帧率）判断倍速上限：
// 4K 只能 1x；1080P60 到 1.25x；1080P30/720P/480P 在零拷贝下可到 2x。
double maxRateForStream(const App& app) {
  int h = app.playInfo.height;
  if (h <= 0) return maxRateForQuality(app.quality);
  if (h >= 2000) return 1.0;
  if (h >= 1000 && app.playInfo.fps > 45.0) return 1.25;
  return 2.0;
}

// 视频源是否提供某档（且存在 AVC/HEVC 硬解流）。playInfo 尚未返回时先按全部可选显示。
bool qualityAvailable(const App& app, int quality) {
  if (app.playInfo.qns.empty()) return true;
  auto has = [&](int qn) {
    for (int q : app.playInfo.qns) if (q == qn) return true;
    return false;
  };
  switch (quality) {
    case 5: return true;  // 自动
    case 4: return has(120);
    case 0: return has(116);
    case 1: return has(80) && !has(116);  // 有 1080P60 时不再单列 1080P
    case 2: return has(74) || has(64);
    case 3: return has(32) || has(16) || has(6);
    default: return false;
  }
}

std::vector<int> visibleQualities(const App& app) {
  std::vector<int> v;
  for (int q : {5, 4, 0, 1, 2, 3}) if (qualityAvailable(app, q)) v.push_back(q);
  if (v.empty()) v.push_back(2);
  return v;
}

// 新视频按“外部默认档”决策：默认档可用就用默认；不可用则选源支持的最高档高亮，
// 但这个回退只作用于当前视频，不写回默认值。
static int resolveEffectiveQuality(const PlayInfo& info, int want) {
  if (want == 5) return 5;
  auto has = [&](int qn) {
    for (int q : info.qns) if (q == qn) return true;
    return false;
  };
  auto can = [&](int q) {
    switch (q) {
      case 4: return has(120);
      case 0: return has(116);
      case 1: return has(80) && !has(116);
      case 2: return has(74) || has(64);
      case 3: return has(32) || has(16) || has(6);
      default: return false;
    }
  };
  if (can(want)) return want;
  for (int q : {4, 0, 1, 2, 3}) if (can(q)) return q;
  return want;
}

const char* qualityLabel(int q) {
  switch (q) {
    case 5: return "自动";
    case 4: return "4K";
    case 0: return "1080P60";
    case 1: return "1080P";
    case 2: return "720P60";
    default: return "480P";
  }
}

// 实际 qn 的可读名称（用于“自动降档至xxx”）
const char* qnName(int qn) {
  switch (qn) {
    case 120: return "4K";
    case 116: return "1080P60";
    case 112: return "1080P+";
    case 80: return "1080P";
    case 74: return "720P60";
    case 64: return "720P";
    case 32: return "480P";
    default: return "较低清晰度";
  }
}

int qualityButtonWidth(int n) {
  if (n <= 0) return 66;
  return std::min(110, (340 - (n - 1) * 4) / n);
}

// 播放页右栏「简介」：参照 bili-duo 的信息卡，留白更松（去掉下载/分享）

// ---------------------------------------------------------------- 播放页互动
static void loadInteraction(App& app) {
  app.act = Interaction{};
  const int gen = ++app.interactGen;
  if (!app.auth.logged() || app.cur.bvid.empty()) {
    app.act.loaded = true;
    app.dirty = true;
    return;
  }
  const bili::Auth auth = app.auth;
  const std::string bvid = app.cur.bvid;
  const long long mid = app.detail.mid > 0 ? app.detail.mid : app.cur.mid;
  app.act.loading = true;
  app.tasks.post([&app, gen, auth, bvid, mid] {
    bool like = false, fav = false, following = false;
    int coin = 0;
    std::string e1, e2;
    bool ok1 = fetchArchiveRelation(auth, bvid, like, coin, fav, e1);
    bool ok2 = mid > 0 ? fetchUserRelation(auth, mid, following, e2) : false;
    app.tasks.postMain([&app, gen, ok1, ok2, like, coin, fav, following, e1, e2] {
      if (gen != app.interactGen) return;
      app.act.loading = false;
      app.act.loaded = ok1 || ok2;
      if (ok1) { app.act.like = like; app.act.coin = coin; app.act.favorite = fav; }
      if (ok2) app.act.following = following;
      app.act.err = ok1 ? (ok2 ? "" : e2) : e1;
      app.dirty = true;
    });
  });
}

static void finishAction(App& app, int gen, bool ok, const std::string& err,
                         const std::string& okMsg) {
  if (gen != app.interactGen) return;
  app.act.loading = false;
  if (!ok) app.act.err = err.empty() ? "操作失败" : err;
  app.notify(ok ? okMsg : ("操作失败：" + app.act.err));
  app.dirty = true;
}

static void toggleFollow(App& app) {
  if (!app.auth.logged()) { app.notify("请先登录"); return; }
  if (app.act.loading) return;
  const long long mid = app.detail.mid > 0 ? app.detail.mid : app.cur.mid;
  if (mid <= 0) { app.notify("缺少 UP 主信息"); return; }
  const bool target = !app.act.following;
  const int gen = app.interactGen;
  app.act.loading = true;
  app.notify(target ? "正在关注…" : "正在取消关注…");
  bili::Auth auth = app.auth;
  app.tasks.post([&app, gen, auth, mid, target] {
    std::string err;
    bool ok = modifyFollow(auth, mid, target, err);
    app.tasks.postMain([&app, gen, ok, err, target] {
      if (gen != app.interactGen) return;
      if (ok) app.act.following = target;
      finishAction(app, gen, ok, err, target ? "已关注" : "已取消关注");
    });
  });
}

static void toggleLike(App& app) {
  if (!app.auth.logged()) { app.notify("请先登录"); return; }
  if (app.act.loading) return;
  const bool target = !app.act.like;
  const int gen = app.interactGen;
  const std::string bvid = app.cur.bvid;
  app.act.loading = true;
  bili::Auth auth = app.auth;
  app.tasks.post([&app, gen, auth, bvid, target] {
    std::string err;
    bool ok = modifyLike(auth, bvid, target, err);
    app.tasks.postMain([&app, gen, ok, err, target] {
      if (gen != app.interactGen) return;
      if (ok) {
        app.act.like = target;
        app.detail.likeCount = std::max(0LL, app.detail.likeCount + (target ? 1 : -1));
      }
      finishAction(app, gen, ok, err, target ? "已点赞" : "已取消点赞");
    });
  });
}

static void giveCoin(App& app) {
  if (!app.auth.logged()) { app.notify("请先登录"); return; }
  if (app.act.loading) return;
  if (app.act.coin >= 2) { app.notify("已经投过 2 枚硬币了"); return; }
  const int gen = app.interactGen;
  const std::string bvid = app.cur.bvid;
  app.act.loading = true;
  app.notify("正在投币…");
  bili::Auth auth = app.auth;
  app.tasks.post([&app, gen, auth, bvid] {
    std::string err;
    bool ok = addCoin(auth, bvid, 1, err);
    app.tasks.postMain([&app, gen, ok, err] {
      if (gen != app.interactGen) return;
      if (ok) {
        app.act.coin = std::min(2, app.act.coin + 1);
        app.detail.coinCount++;
        finishAction(app, gen, true, err, "已投币 1 枚");
        return;
      }
      if (err.find("非法访问") != std::string::npos ||
          err.find("风控") != std::string::npos) {
        app.act.loading = false;
        app.act.err = "B站风控：投币需要人机验证";
        app.notify("投币被 B 站风控拦截，需先在手机 B 站完成一次人机验证");
        app.dirty = true;
        return;
      }
      finishAction(app, gen, false, err, "");
    });
  });
}

static void toggleFavorite(App& app) {
  if (!app.auth.logged()) { app.notify("请先登录"); return; }
  if (app.act.loading) return;
  const bool target = !app.act.favorite;
  const int gen = app.interactGen;
  const long long aid = app.detail.aid > 0 ? app.detail.aid : app.cur.aid;
  app.act.loading = true;
  app.notify(target ? "正在收藏…" : "正在取消收藏…");
  bili::Auth auth = app.auth;
  app.tasks.post([&app, gen, auth, aid, target] {
    std::string err;
    bool ok = modifyFavorite(auth, aid, target, err);
    app.tasks.postMain([&app, gen, ok, err, target] {
      if (gen != app.interactGen) return;
      if (ok) {
        app.act.favorite = target;
        app.detail.favCount = std::max(0LL, app.detail.favCount + (target ? 1 : -1));
      }
      finishAction(app, gen, ok, err, target ? "已收藏" : "已取消收藏");
    });
  });
}

static void activateAboutAction(App& app) {
  switch (app.aboutAction) {
    case 0: toggleFollow(app); break;
    case 1: toggleLike(app); break;
    case 2:
      if (app.coinDisabled) app.notify("投币已关闭：B站风控要求人机验证");
      else giveCoin(app);
      break;
    default: toggleFavorite(app); break;
  }
}


static void drawActIcon(App& app, const char* name, const SDL_Rect& box, SDL_Color tint) {
  std::string path = app.paths.assets + "/icons/" + name + ".png";
  if (SDL_Texture* tex = app.canvas.image(path, std::string("acticon:") + name, 32))
    app.canvas.drawImageTint(tex, box, tint);
}

static void drawRing(Canvas& c, int cx, int cy, int r, double progress, SDL_Color col) {
  if (progress <= 0.0) return;
  if (progress > 1.0) progress = 1.0;
  const int steps = std::max(2, static_cast<int>(std::ceil(progress * 72)));
  double a0 = -1.57079632679;
  double a1 = a0 + 6.28318530718 * progress;
  int px = cx + static_cast<int>(std::lround(std::cos(a0) * r));
  int py = cy + static_cast<int>(std::lround(std::sin(a0) * r));
  for (int i = 1; i <= steps; ++i) {
    double a = a0 + (a1 - a0) * i / steps;
    int nx = cx + static_cast<int>(std::lround(std::cos(a) * r));
    int ny = cy + static_cast<int>(std::lround(std::sin(a) * r));
    c.line(px, py, nx, ny, 3, col);
    px = nx; py = ny;
  }
}

static void markPseudoCoin(App& app) {
  if (app.pseudoCoin) return;
  app.pseudoCoin = true;
  app.act.coin = std::max(1, app.act.coin);
  app.detail.coinCount++;
}

static void completeTriple(App& app) {
  if (!app.auth.logged()) {
    app.notify("请先登录后再一键三连");
    app.tripleActive = false;
    app.tripleDone = false;
    return;
  }
  if (app.act.loading) return;
  const bool needLike = !app.act.like;
  const bool needFav = !app.act.favorite;
  if (!needLike && !needFav) {
    markPseudoCoin(app);
    app.notify("一键三连完成（投币为演示状态）");
    app.dirty = true;
    return;
  }
  const int gen = app.interactGen;
  const bili::Auth auth = app.auth;
  const std::string bvid = app.cur.bvid;
  const long long aid = app.detail.aid > 0 ? app.detail.aid : app.cur.aid;
  app.act.loading = true;
  app.tasks.post([&app, gen, auth, bvid, aid, needLike, needFav] {
    std::string el, ef;
    bool okL = needLike ? modifyLike(auth, bvid, true, el) : true;
    bool okF = needFav ? modifyFavorite(auth, aid, true, ef) : true;
    app.tasks.postMain([&app, gen, okL, okF, needLike, needFav, el, ef] {
      if (gen != app.interactGen) return;
      app.act.loading = false;
      if (okL && needLike) { app.act.like = true; app.detail.likeCount++; }
      if (okF && needFav) { app.act.favorite = true; app.detail.favCount++; }
      if (okL && okF) {
        markPseudoCoin(app);
        app.notify("一键三连完成（投币为演示状态）");
      } else {
        app.notify(std::string("一键三连部分失败：") + (okL ? ef : el));
      }
      app.dirty = true;
    });
  });
}

void drawAboutTab(App& app, const SDL_Rect& panel, const SDL_Rect& view) {
  Canvas& c = app.canvas;
  const Detail& d = app.detail;
  int x = panel.x + 18;
  int w = panel.w - 36;
  const std::string& desc = d.desc.empty() ? app.cur.desc : d.desc;
  int descLines = 0;
  if (!desc.empty()) descLines = static_cast<int>(c.wrap(desc, w, 17).size());
  const int infoBlockH = 20 + 30 + 60 + 34 + 18;
  const int descBottomRel = 14 + 136 + 18 + 16 + 64 + 16 + 44 + 22 + 18 + 30 + descLines * 29;
  const bool showInfo = descBottomRel + 24 + infoBlockH <= view.h;
  const int infoStartRel = showInfo ? std::max(descBottomRel + 24, view.h - infoBlockH)
                                    : descBottomRel + 24;
  int contentH = std::max(showInfo ? infoStartRel + infoBlockH : descBottomRel + 24 + 34 + 18,
                          view.h);
  int maxScroll = std::max(0, contentH - view.h);
  app.aboutScroll = std::clamp(app.aboutScroll, 0, maxScroll);
  int y = view.y + 14 - app.aboutScroll;

  // 视频卡：左封面 + 右标题/播放/互动数据
  Card card;
  card.cover = d.cover.empty() ? app.cur.cover : d.cover;
  card.title = d.title.empty() ? app.cur.title : d.title;
  card.seed = 12;
  SDL_Rect cov{x, y, 196, 110};
  drawCardCover(app, cov, card, false);
  int tx = x + 212;
  int tw = w - 212;
  if (d.loading && d.title.empty()) {
    c.text("正在加载视频信息…", tx, y + 8, theme::TEXT_FAINT, 18);
  } else {
    c.paragraph(card.title, tx, y - 2, tw, 27, theme::TEXT, 20, 2);
  }
  c.text(fmtCount(d.play > 0 ? d.play : app.cur.play) + "播放", tx, y + 56,
         theme::TEXT_FAINT, 15);
  char stat[160];
  std::snprintf(stat, sizeof(stat), "点赞 %s  ·  投币 %s  ·  收藏 %s",
                fmtCount(d.likeCount).c_str(), fmtCount(d.coinCount).c_str(),
                fmtCount(d.favCount).c_str());
  c.textEllipsis(stat, tx, y + 80, tw, theme::TEXT_DIM, 14);
  y += 136;
  c.hline(x, x + w, y, theme::LINE);
  y += 18;

  if (d.pgc) {
    std::string kind = d.pgcType == 2 ? "影视" : "番剧";
    std::string line = kind;
    if (!d.newEp.empty()) line += " · " + d.newEp;
    else line += " · 全" + std::to_string(d.totalEp) + "话";
    c.text(line, x, y, theme::TEXT, 18);
    if (d.score > 0) {
      char sc[64]; std::snprintf(sc, sizeof(sc), "评分 %.1f", d.score);
      c.text(sc, x, y + 32, theme::ACCENT, 16);
    }
    y += 72;
    c.hline(x, x + w, y, theme::LINE);
    y += 18;
  } else {
  // UP 主行
  SDL_Rect av{x, y, 56, 56};
  Card fc;
  fc.face = d.face.empty() ? app.cur.face : d.face;
  if (SDL_Texture* face = faceTextureFor(app, fc)) {
    c.drawImage(face, av);
  } else {
    c.circle(x + 28, y + 28, 28, hsv(12, 0.35f, 0.45f));
    c.textCenter("UP", x + 28, y + 15, theme::TEXT, 19);
  }
  c.textEllipsis(d.author.empty() ? app.cur.up : d.author, x + 72, y + 2, w - 170,
                 theme::TEXT, 20);
  std::string upline = "UP主";
  long long mid = d.mid > 0 ? d.mid : app.cur.mid;
  if (mid > 0) upline += " · mid " + std::to_string(mid);
  upline += " · 空间 ›";
  c.textEllipsis(upline, x + 72, y + 34, w - 170, theme::TEXT_FAINT, 14);
  const bool aboutFocus = app.rightTab == RT_ABOUT;
  SDL_Rect follow{x + w - 84, y + 11, 84, 34};
  app.aboutRects[0] = follow;
  c.roundRect(follow, 17, app.act.following ? theme::SURFACE3 : theme::ACCENT_SOFT);
  if (aboutFocus && app.aboutAction == 0) c.roundRectOutline(follow, 17, 2, theme::TEXT);
  c.textCenter(app.act.following ? "已关注" : "+ 关注", follow.x + follow.w / 2,
               follow.y + 7, app.act.following ? theme::TEXT_DIM : theme::TEXT, 15);
  y += 64;
  y += 16;

  // 操作按钮：点赞/投币/收藏（真实状态）
  const char* acts[3];
  acts[0] = app.act.like ? "已点赞" : "点赞";
  if (app.coinDisabled) acts[1] = app.pseudoCoin ? "已投币（伪）" : "投币（风控）";
  else acts[1] = app.act.coin > 0 ? "已投币" : "投币";
  acts[2] = app.act.favorite ? "已收藏" : "收藏";
  const char* icons[3] = {"like", "coin", "fav"};
  // 按下先静默 0.2s，避免单击也闪出三连动画；之后 1.0s 画满一圈。
  const double tripleElapsed = app.tripleActive ? (app.now - app.tripleStart) : 0.0;
  const bool tripleVisible = app.tripleActive && tripleElapsed >= 0.20;
  double tripleP = tripleVisible
      ? std::clamp((tripleElapsed - 0.20) / 1.0, 0.0, 1.0) : 0.0;
  int shake = (tripleVisible && !app.tripleDone)
      ? static_cast<int>(std::lround(std::sin(app.now * 55.0) * 3.0)) : 0;
  int bw = (w - 20) / 3;
  for (int i = 0; i < 3; ++i) {
    SDL_Rect b{x + i * (bw + 10), y, bw, 44};
    app.aboutRects[i + 1] = b;
    bool disabled = (i == 1 && app.coinDisabled);
    bool on = (i == 0 && app.act.like) || (i == 1 && app.pseudoCoin) ||
              (i == 1 && !app.coinDisabled && app.act.coin > 0) ||
              (i == 2 && app.act.favorite);
    c.roundRect(b, 22, disabled ? theme::SURFACE : (on ? theme::ACCENT_SOFT : theme::SURFACE2));
    if (aboutFocus && app.aboutAction == i + 1 && !disabled)
      c.roundRectOutline(b, 22, 2, theme::TEXT);
    int ox = (i == 0) ? shake : 0;
    int tw = c.measure(acts[i], 15);
    int total = 22 + 10 + tw;
    int sx = b.x + (b.w - total) / 2 + ox;
    SDL_Rect ib{sx, b.y + 11, 22, 22};
    SDL_Color col = disabled ? theme::TEXT_FAINT : (on ? theme::ACCENT : theme::TEXT_DIM);
    drawActIcon(app, icons[i], ib, col);
    c.text(acts[i], sx + 32, b.y + 11,
           disabled ? theme::TEXT_FAINT : (on ? theme::TEXT : theme::TEXT_DIM), 15);
    if (tripleVisible && (i == 1 || i == 2)) {
      drawRing(c, ib.x + 11, ib.y + 11, 13, tripleP, theme::ACCENT);
    }
  }
  y += 44;
  y += 22;
  c.hline(x, x + w, y, theme::LINE);
  }
  y += 18;

  // 简介全文
  c.text("简介", x, y, theme::TEXT, 21);
  y += 34;
  std::string body = desc;
  if (body.empty()) body = d.loading ? "简介加载中…" : "暂无简介。";
  c.paragraph(body, x, y, w, 29, desc.empty() ? theme::TEXT_FAINT : theme::TEXT_DIM, 17, -1);
  y += descLines * 29;
  // 简介短时把“视频信息”推到面板底部；简介长时顺序下排并允许滚动
  y = view.y + infoStartRel - app.aboutScroll;

  if (showInfo) {
    // 视频信息：简介较短时用固定信息块填满底部，避免大片空白
    c.hline(x, x + w, y, theme::LINE);
    y += 20;
    c.text("视频信息", x, y, theme::TEXT, 18);
    y += 30;
    std::string dur = d.duration > 0 ? fmtTime(d.duration) : "--:--";
    std::string date = d.pubdate > 0 ? fmtDate(d.pubdate) : "未知";
    std::string tname = d.tname.empty() ? "视频" : d.tname;
    std::string bvid = app.cur.bvid.empty() ? "—" : app.cur.bvid;
    const char* k1[2] = {"分区", "时长"};
    std::string v1[2] = {tname, dur};
    const char* k2[2] = {"发布", "BV号"};
    std::string v2[2] = {date, bvid};
    if (d.pgc) {
      k1[0] = "类型"; v1[0] = d.pgcType == 2 ? "影视" : "番剧";
      k1[1] = "集数"; v1[1] = std::to_string(d.totalEp) + " 话";
      k2[0] = "评分"; v2[0] = d.score > 0 ? std::to_string(d.score).substr(0, 3) : "暂无";
      k2[1] = "状态"; v2[1] = d.newEp.empty() ? "连载中" : d.newEp;
    }
    for (int i = 0; i < 2; ++i) {
      c.text(k1[i], x, y + i * 30, theme::TEXT_FAINT, 15);
      c.text(v1[i], x + 72, y + i * 30, theme::TEXT_DIM, 15);
      c.text(k2[i], x + w / 2, y + i * 30, theme::TEXT_FAINT, 15);
      c.text(v2[i], x + w / 2 + 72, y + i * 30, theme::TEXT_DIM, 15);
    }
    y += 60;
  }
  // 底部标签（简介较长时钉在面板底部，避免末尾留白）
  if (!showInfo && contentH <= view.h) y = view.y + view.h - 52;
  const char* tagsVideo[] = {"视频", "双屏", "原生"};
  std::string pgcTag = d.pgcType == 2 ? "影视" : "番剧";
  std::string pgcTag2 = "全" + std::to_string(d.totalEp) + "话";
  std::string pgcTag3 = d.score > 0 ? ("评分 " + std::to_string(d.score).substr(0, 3)) : "哔哩哔哩";
  const char* tagsPgc[] = {pgcTag.c_str(), pgcTag2.c_str(), pgcTag3.c_str()};
  const char** tags = d.pgc ? tagsPgc : tagsVideo;
  int tx2 = x;
  for (int i = 0; i < 3; ++i) {
    int cw = c.measure(tags[i], 15) + 28;
    SDL_Rect r{tx2, y, cw, 34};
    c.roundRect(r, 17, theme::SURFACE2);
    c.textCenter(tags[i], r.x + r.w / 2, r.y + 7, theme::TEXT_FAINT, 15);
    tx2 += cw + 10;
  }
}

// ---------------- 评论：头像 / 等级 / 楼中楼 ----------------
SDL_Texture* commentAvatar(App& app, const std::string& url, int size) {
  if (url.empty()) return nullptr;
  std::string path = coverVariantPath(app.paths, url, 96, 96);
  if (!fileReadable(path)) {
    ensureImageDownload(app, url, 96, 96);
    return nullptr;
  }
  return app.canvas.imageRounded(path, "cmt:" + path + ":" + std::to_string(size), 96,
                                 std::max(4, size / 2));
}

struct RichAtom {
  std::string text;
  std::string url;
  int w = 0;
};

void richAtoms(Canvas& c, const std::string& text,
               const std::map<std::string, std::string>& emotes, int size,
               std::vector<RichAtom>& out) {
  for (size_t i = 0; i < text.size();) {
    if (text[i] == '[') {
      size_t j = text.find(']', i + 1);
      if (j != std::string::npos && j - i <= 16) {
        std::string code = text.substr(i, j - i + 1);
        auto it = emotes.find(code);
        if (it != emotes.end()) {
          out.push_back(RichAtom{"", it->second, size + 2});
          i = j + 1;
          continue;
        }
      }
    }
    int len = 1;
    unsigned char ch = static_cast<unsigned char>(text[i]);
    if ((ch & 0xE0) == 0xC0) len = 2;
    else if ((ch & 0xF0) == 0xE0) len = 3;
    else if ((ch & 0xF8) == 0xF0) len = 4;
    if (i + len > text.size()) len = 1;
    RichAtom a;
    a.text = text.substr(i, len);
    a.w = c.measure(a.text, size);
    out.push_back(std::move(a));
    i += len;
  }
}

int richLineCount(Canvas& c, const std::string& text,
                  const std::map<std::string, std::string>& emotes, int textW, int size,
                  int maxLines) {
  std::vector<RichAtom> atoms;
  richAtoms(c, text, emotes, size, atoms);
  int x = 0, lines = 1;
  for (const RichAtom& a : atoms) {
    if (x > 0 && x + a.w > textW) {
      ++lines;
      x = 0;
      if (lines > maxLines) return maxLines + 1;
    }
    x += a.w;
  }
  return lines;
}

void drawRichText(App& app, const std::string& text,
                  const std::map<std::string, std::string>& emotes, int x, int y, int textW,
                  int lineH, int size, SDL_Color color, int maxLines) {
  Canvas& c = app.canvas;
  std::vector<RichAtom> atoms;
  richAtoms(c, text, emotes, size, atoms);
  int cx = x, cy = y, line = 0;
  for (const RichAtom& a : atoms) {
    if (cx > x && cx + a.w > x + textW) {
      cx = x;
      cy += lineH;
      ++line;
      if (line >= maxLines) return;
    }
    if (!a.url.empty()) {
      std::string path = coverVariantPath(app.paths, a.url, 64, 64);
      if (fileReadable(path)) {
        if (SDL_Texture* tex = c.image(path, "emote:" + path, size))
          c.drawImage(tex, SDL_Rect{cx, cy + (lineH - size) / 2, size, size});
      } else {
        ensureImageDownload(app, a.url, 64, 64);
        c.text("[图]", cx, cy, theme::TEXT_FAINT, size - 2);
      }
    } else {
      c.text(a.text, cx, cy, color, size);
    }
    cx += a.w;
  }
}

int commentLines(Canvas& c, const std::string& text, int textW,
                 const std::map<std::string, std::string>* emotes = nullptr) {
  if (emotes && !emotes->empty())
    return richLineCount(c, text, *emotes, textW, 18, 1000);
  int w = c.measure(text, 18);
  return std::max(1, (w + textW - 1) / textW);
}

constexpr int kSubPageSize = 5;

int subPageTotal(const Comment& cm) {
  int n = std::max(cm.replies, static_cast<int>(cm.children.size()));
  return std::max(1, (n + kSubPageSize - 1) / kSubPageSize);
}

int commentHeight(Canvas& c, const Comment& cm, int textW, bool expanded) {
  int lines = commentLines(c, cm.text, textW, &cm.emotes);
  int h = 32 + lines * 26 + 30;
  if (expanded) {
    int start = cm.subPage * kSubPageSize;
    int end = std::min(static_cast<int>(cm.children.size()), start + kSubPageSize);
    for (int i = start; i < end; ++i) {
      int sl = commentLines(c, cm.children[i].text, textW - 42,
                            &cm.children[i].emotes);
      h += 12 + sl * 22 + 38;
    }
    h += 26;  // 楼中楼页码
    if (cm.subLoading && static_cast<int>(cm.children.size()) <= start) h += 30;
  }
  return h;
}

void ensureCommentVisible(App& app) {
  if (app.detail.comments.empty()) return;
  app.commentCursor = clampInt(app.commentCursor, 0, (int)app.detail.comments.size() - 1);
  int textW = 528 - 94;
  int y = 8;
  for (int i = 0; i < app.commentCursor; ++i)
    y += commentHeight(app.canvas, app.detail.comments[i], textW,
                       app.detail.comments[i].expanded);
  const Comment& sel = app.detail.comments[app.commentCursor];
  int h = commentHeight(app.canvas, sel, textW, sel.expanded);
  int viewH = 684 - 82 - 52;
  if (sel.expanded) {
    // 展开楼中楼后固定从这条评论顶部开始显示
    app.bodyScroll = std::max(0, y - 4);
  } else if (h > viewH) {
    app.bodyScroll = std::max(0, y - 4);
  } else {
    if (y < app.bodyScroll) app.bodyScroll = y;
    if (y + h > app.bodyScroll + viewH) app.bodyScroll = y + h - viewH;
  }
  app.bodyScroll = std::max(0, app.bodyScroll);
}

void scrollCommentTo(App& app, int idx) {
  int textW = 528 - 94;
  int y = 8;
  for (int i = 0; i < idx && i < (int)app.detail.comments.size(); ++i)
    y += commentHeight(app.canvas, app.detail.comments[i], textW,
                       app.detail.comments[i].expanded);
  app.bodyScroll = std::max(0, y - 4);
}

void fetchSubPage(App& app, int idx, int pn) {
  if (idx < 0 || idx >= (int)app.detail.comments.size()) return;
  Comment& cm = app.detail.comments[idx];
  if (cm.subLoading) return;
  cm.subLoading = true;
  const int gen = app.detailGen;
  const long long aid = app.detail.pgc
      ? (app.detail.aid > 0 ? app.detail.aid : app.detail.epId)
      : app.detail.aid;
  const bool pgc = app.detail.pgc;
  const long long rpid = cm.rpid;
  bili::Auth auth = app.auth;
  app.tasks.post([&app, gen, aid, rpid, auth, pn, pgc] {
    std::vector<Comment> subs;
    std::string err;
    bool ok = pgc ? fetchSubRepliesFor(auth, 1, aid, rpid, subs, err, pn, 20)
                  : fetchSubReplies(auth, aid, rpid, subs, err, pn, 20);
    app.tasks.postMain([&app, gen, rpid, ok, subs, err]() mutable {
      if (gen != app.detailGen) return;
      for (Comment& c : app.detail.comments) {
        if (c.rpid != rpid) continue;
        c.subLoading = false;
        if (ok) {
          for (Comment& sub : subs) {
            bool dup = false;
            for (const Comment& old : c.children)
              if (old.rpid == sub.rpid) { dup = true; break; }
            if (!dup) c.children.push_back(std::move(sub));
          }
          c.subLoaded = (int)c.children.size() >= c.replies;
        } else {
          app.notify("楼中楼翻页加载失败");
        }
        break;
      }
      app.dirty = true;
    });
  });
}

bool pageSubReplies(App& app, int dir) {
  if (app.rightTab != RT_COMMENTS) return false;
  int idx = app.commentCursor;
  if (idx < 0 || idx >= (int)app.detail.comments.size()) return false;
  Comment& cm = app.detail.comments[idx];
  if (!cm.expanded) return false;
  int total = subPageTotal(cm);
  int np = cm.subPage + dir;
  if (np < 0 || np >= total) return false;
  cm.subPage = np;
  scrollCommentTo(app, idx);
  int start = np * kSubPageSize;
  if (start >= (int)cm.children.size() && (int)cm.children.size() < cm.replies) {
    fetchSubPage(app, idx, (int)cm.children.size() / 20 + 1);
  }
  app.dirty = true;
  return true;
}

void toggleCommentReplies(App& app, int idx) {
  if (idx < 0 || idx >= (int)app.detail.comments.size()) return;
  Comment& cm = app.detail.comments[idx];
  if (cm.expanded) {
    cm.expanded = false;
    app.dirty = true;
    return;
  }
  // 主接口通常只给 2 条预览；回复数大于预览数时必须补拉完整楼中楼。
  if (cm.subLoaded) {
    cm.expanded = true;
    cm.subPage = 0;
    scrollCommentTo(app, idx);
    app.dirty = true;
    return;
  }
  if (cm.replies <= 0) {
    app.notify("这条评论没有楼中楼");
    return;
  }
  if (cm.subLoading) return;
  cm.expanded = true;  // 先展示已有预览，完整结果回来再替换
  cm.subPage = 0;
  cm.subLoading = true;
  scrollCommentTo(app, idx);
  const int gen = app.detailGen;
  const long long aid = app.detail.aid;
  const long long rpid = cm.rpid;
  bili::Auth auth = app.auth;
  app.tasks.post([&app, gen, aid, rpid, auth, idx] {
    std::vector<Comment> subs;
    std::string err;
    bool ok = fetchSubReplies(auth, aid, rpid, subs, err, 1, 20);
    app.tasks.postMain([&app, gen, rpid, idx, ok, subs, err]() mutable {
      if (gen != app.detailGen) return;
      for (Comment& c : app.detail.comments) {
        if (c.rpid != rpid) continue;
        c.subLoading = false;
        c.subLoaded = true;
        if (ok) {
          c.children = std::move(subs);
          c.expanded = true;
          scrollCommentTo(app, idx);
        } else {
          c.expanded = false;
          app.notify("楼中楼加载失败");
        }
        break;
      }
      app.dirty = true;
    });
  });
}

std::string rawImagePath(const Paths& p, const std::string& url) {
  unsigned long long h = 1469598103934665603ull;
  for (unsigned char ch : url) { h ^= ch; h *= 1099511628211ull; }
  char buf[64];
  std::snprintf(buf, sizeof buf, "%016llx", h);
  return p.cache + "/covers/r" + buf;
}

bool ensureRawImage(App& app, const std::string& url) {
  if (url.empty()) return false;
  std::string path = rawImagePath(app.paths, url);
  if (fileReadable(path)) return true;
  if (app.coverQueued.count(path) || app.coverFailed.count(path)) return false;
  app.coverQueued.insert(path);
  app.tasks.post([&app, url, path] {
    std::string err;
    bool ok = fq::builtinDownload(url, path, 20, &err);
    app.tasks.postMain([&app, ok, path, err] {
      app.coverQueued.erase(path);
      if (ok) app.dirty = true;
      else { app.coverFailed.insert(path); fq::logWarn("raw image failed: %s", err.c_str()); }
    });
  });
  return false;
}

int dynMediaHeight(App& app, const Dynamic& d) {
  if (!d.bvid.empty() && !d.cover.empty()) return 213;   // 视频：16:9 完整封面
  if (d.images.size() > 1) return 132;                  // 多图：缩略图
  if (d.images.size() == 1) {
    const DynImage& im = d.images[0];
    ensureRawImage(app, im.url);                        // 原图，不裁切
    std::string p = rawImagePath(app.paths, im.url);
    int w = im.w, h = im.h;
    if (SDL_Texture* t = app.canvas.image(p, "dynraw:" + p, 1200))
      SDL_QueryTexture(t, nullptr, nullptr, &w, &h);
    if (w <= 0 || h <= 0) return 213;
    int th = (int)std::lround(378.0 * h / w);
    return clampInt(th, 90, 220);
  }
  return 0;
}

bool dynHasForwardVideo(const Dynamic& d) {
  return d.orig && !d.orig->bvid.empty();
}

int dynMediaCount(const Dynamic& d) {
  return std::min<int>(3, (int)d.images.size()) + (dynHasForwardVideo(d) ? 1 : 0);
}

int dynNestedMediaHeight(App& app, const Dynamic& d) {
  bool vid = dynHasForwardVideo(d);
  if (d.images.empty() && !vid) return 0;
  if (d.images.empty() && vid) return 199;  // 只有转发视频：16:9 大图占位
  (void)app;
  return 96;                                 // 图片 + 视频占位一排
}

int dynNestedHeight(App& app, const Dynamic& d) {
  if (!d.orig) return 0;
  int mh = dynNestedMediaHeight(app, d);
  int titleH = dynHasForwardVideo(d) ? 46 : 0;
  return 90 + mh + titleH + 12;
}

int dynCardHeight(App& app, const Dynamic& d) {
  if (d.orig) return 108 + dynNestedHeight(app, d) + 44;
  int mh = dynMediaHeight(app, d);
  return mh > 0 ? 108 + mh + 44 : 154;
}

void drawDynImageFit(App& app, const std::string& url, SDL_Rect box, bool raw) {
  Canvas& c = app.canvas;
  std::string p;
  SDL_Texture* t = nullptr;
  if (raw) {
    ensureRawImage(app, url);
    p = rawImagePath(app.paths, url);
    t = c.image(p, "dynraw:" + p, 1200);
  } else {
    ensureImageDownload(app, url, 960, 540);
    p = coverVariantPath(app.paths, url, 960, 540);
    t = c.image(p, "dynvid:" + p, 960);
  }
  if (!t) { c.roundRect(box, 8, theme::SURFACE3); return; }
  int iw = 0, ih = 0;
  SDL_QueryTexture(t, nullptr, nullptr, &iw, &ih);
  if (iw <= 0 || ih <= 0) { c.drawImageCover(t, box); return; }
  int w = box.w, h = (int)std::lround((double)box.w * ih / iw);
  if (h > box.h) { h = box.h; w = (int)std::lround((double)box.h * iw / ih); }
  SDL_Rect dst{box.x + (box.w - w) / 2, box.y + (box.h - h) / 2, w, h};
  c.drawImage(t, dst);
}

int dynCommentTextW();
int dynCommentViewH();
void ensureDynCommentVisible(App& app);

void drawDynamicPage(App& app) {
  Canvas& c = app.canvas;
  const int top = PANEL + APPBAR_H + 18;
  const int bottom = BOTTOM;
  const int leftX = CONTENT_X;
  const int leftW = 430;
  const int rightX = leftX + leftW + 14;
  const int rightW = W - rightX - 16;

  c.roundRect(SDL_Rect{leftX, top, leftW, bottom - top}, 18, theme::SURFACE);
  c.roundRect(SDL_Rect{rightX, top, rightW, bottom - top}, 18, theme::SURFACE);

  // 左：关注动态时间线
  if (app.dynLoading && app.dyns.empty()) {
    c.text("正在加载关注动态…", leftX + 20, top + 20, theme::TEXT_DIM, 18);
  } else if (app.dynError && app.dyns.empty()) {
    c.text(app.dynErr.empty() ? "动态加载失败" : app.dynErr, leftX + 20, top + 20,
           theme::TEXT_DIM, 17);
  } else if (app.dyns.empty()) {
    c.text("还没有关注动态", leftX + 20, top + 20, theme::TEXT_DIM, 18);
  } else {
    SDL_Rect lv{leftX + 6, top + 6, leftW - 12, bottom - top - 12};
    c.setClip(lv);
    int y = top + 10 - app.dynScroll;
    for (int i = 0; i < (int)app.dyns.size(); ++i) {
      const Dynamic& d = app.dyns[i];
      int mediaH = dynMediaHeight(app, d);
      int cardH = dynCardHeight(app, d);
      if (y + cardH < top) { y += cardH + 10; continue; }
      if (y > bottom) break;
      bool sel = i == app.dynFocus;
      SDL_Rect card{leftX + 12, y, leftW - 24, cardH};
      c.roundRect(card, 14, sel ? theme::SURFACE2 : theme::SURFACE);
      if (sel) c.roundRectOutline(card, 14, 1, theme::withAlpha(theme::ACCENT, 160));
      ensureImageDownload(app, d.face, 96, 96);
      std::string fp = coverVariantPath(app.paths, d.face, 96, 96);
      if (SDL_Texture* tx = c.image(fp, "dynface:" + fp, 64))
        c.drawImageCover(tx, SDL_Rect{card.x + 14, y + 12, 30, 30});
      else
        c.circle(card.x + 29, y + 27, 15, hsv(i * 53 + 20, 0.4f, 0.5f));
      c.text(d.user, card.x + 54, y + 10, theme::TEXT, 17);
      c.text(d.time, card.x + 54, y + 31, theme::TEXT_FAINT, 13);
      c.text(d.kind, card.x + card.w - 62, y + 13, theme::ACCENT, 13);
      std::string text = d.text.empty() ? d.title : d.text;
      if (text.empty()) text = "（无文字内容）";
      c.paragraph(text, card.x + 14, y + 52, card.w - 28, 24, theme::TEXT, 16,
                  (mediaH > 0 || d.orig) ? 2 : 4);
      if (mediaH > 0) {
        if (!d.bvid.empty() && !d.cover.empty()) {
          // 视频：完整显示 16:9 封面
          SDL_Rect box{card.x + 14, y + 108, card.w - 28, mediaH};
          c.roundRect(box, 8, theme::SURFACE3);
          drawDynImageFit(app, d.cover, box, false);
          if (sel) c.roundRectOutline(box, 8, 2, theme::ACCENT);
        } else if (d.images.size() == 1) {
          // 单图：原图完整显示，等比缩放，限高
          SDL_Rect box{card.x + 14, y + 108, card.w - 28, mediaH};
          c.roundRect(box, 8, theme::SURFACE3);
          drawDynImageFit(app, d.images[0].url, box, true);
          if (sel) c.roundRectOutline(box, 8, 2, theme::ACCENT);
        } else if (d.images.empty()) {
          // 无媒体
        } else {
          // 多图：缩略图网格
          int n = std::min<int>(3, (int)d.images.size());
          int iw = (card.w - 28 - 8 * (n - 1)) / n;
          int ih = mediaH;
          for (int k = 0; k < n; ++k) {
            const DynImage& im = d.images[k];
            ensureImageDownload(app, im.url, 480, 480);
            std::string ip = coverVariantPath(app.paths, im.url, 480, 480);
            SDL_Rect ir{card.x + 14 + k * (iw + 8), y + 108, iw, ih};
            if (SDL_Texture* tx = c.image(ip, "dynimg:" + ip, 480))
              c.drawImageCover(tx, ir);
            else
              c.roundRect(ir, 8, theme::SURFACE3);
            if (sel && k == app.dynImage)
              c.roundRectOutline(ir, 8, 2, theme::ACCENT);
          }
          if ((int)d.images.size() > 3)
            c.text("+" + std::to_string((int)d.images.size() - 3),
                   card.x + card.w - 50, y + 108 + mediaH - 30, theme::TEXT, 14);
        }
      }
      if (d.orig) {
        const Dynamic& o = *d.orig;
        int nh = dynNestedHeight(app, d);
        SDL_Rect nb{card.x + 14, y + 108, card.w - 28, nh};
        c.roundRect(nb, 10, theme::SURFACE2);
        c.roundRectOutline(nb, 10, 1, theme::withAlpha(theme::LINE, 120));
        int nx = nb.x + 12;
        int nw = nb.w - 24;
        ensureImageDownload(app, o.face, 64, 64);
        std::string fp = coverVariantPath(app.paths, o.face, 64, 64);
        if (SDL_Texture* ft = c.image(fp, "dynface:" + fp, 48))
          c.drawImageCover(ft, SDL_Rect{nx, nb.y + 10, 24, 24});
        else
          c.circle(nx + 12, nb.y + 22, 12, hsv(120, 0.35f, 0.45f));
        c.textEllipsis(o.user.empty() ? "原动态" : o.user, nx + 32, nb.y + 10, nw - 90,
                       theme::TEXT, 15);
        c.textRight(o.kind, nb.x + nb.w - 12, nb.y + 12, theme::ACCENT, 12);

        int mh = dynNestedMediaHeight(app, d);
        int ty = nb.y + 40;
        bool hasVid = dynHasForwardVideo(d);
        int imgCount = std::min<int>(3, (int)d.images.size());
        int vidIdx = imgCount;
        if (mh == 0) {
          c.paragraph(o.text.empty() ? "（原动态无文字内容）" : o.text, nx, ty, nw, 24,
                      theme::TEXT, 16, 2);
        } else if (d.images.empty() && hasVid) {
          SDL_Rect box{nx, nb.y + 90, nw, mh};
          c.roundRect(box, 8, theme::SURFACE3);
          ensureImageDownload(app, o.cover, 960, 540);
          std::string cp = coverVariantPath(app.paths, o.cover, 960, 540);
          if (SDL_Texture* tx = c.image(cp, "dynvid:" + cp, 960))
            c.drawImageCover(tx, box);
          c.roundRect(SDL_Rect{box.x + box.w / 2 - 26, box.y + box.h / 2 - 26, 52, 52}, 26,
                      theme::withAlpha(BLACK, 150));
          kit::iconPlay(c, box.x + box.w / 2, box.y + box.h / 2, 26, WHITE);
          if (app.dynImage == 0)
            c.roundRectOutline(box, 8, 2, theme::ACCENT);
        } else {
          c.paragraph(o.text.empty() ? o.title : o.text, nx, ty, nw, 20, theme::TEXT, 14, 2);
          int n = dynMediaCount(d);
          int cols = std::min(4, std::max(1, n));
          int gap = 8;
          int iw = (nw - gap * (cols - 1)) / cols;
          for (int k = 0; k < cols; ++k) {
            SDL_Rect ir{nx + k * (iw + gap), nb.y + 90, iw, mh};
            c.roundRect(ir, 6, theme::SURFACE3);
            bool isVid = hasVid && k == vidIdx;
            std::string url = isVid ? o.cover : d.images[k].url;
            ensureImageDownload(app, url, 480, 480);
            std::string ip = coverVariantPath(app.paths, url, 480, 480);
            if (SDL_Texture* tx = c.image(ip, "dynm:" + ip, 480)) {
              c.drawImageCover(tx, ir);
            }
            if (isVid) {
              c.roundRect(SDL_Rect{ir.x + ir.w / 2 - 18, ir.y + ir.h / 2 - 18, 36, 36}, 18,
                          theme::withAlpha(BLACK, 150));
              kit::iconPlay(c, ir.x + ir.w / 2, ir.y + ir.h / 2, 18, WHITE);
            }
            if (app.dynImage == k)
              c.roundRectOutline(ir, 6, 2, theme::ACCENT);
          }
        }
        if (hasVid)
          c.paragraph(o.title, nx, nb.y + 90 + mh + 4, nw, 22, theme::TEXT, 18, 2);
      }
      char foot[128];
      std::snprintf(foot, sizeof foot, "赞 %s   ·   评论 %s", fmtCount(d.likeCount).c_str(),
                    fmtCount(d.commentCount).c_str());
      c.text(foot, card.x + 14, y + cardH - 30, theme::TEXT_FAINT, 13);
      y += cardH + 10;
    }
    c.clearClip();
  }

  // 右：选中动态的评论区
  const int rx = rightX + 14;
  const int rw = rightW - 28;
  c.text("评论", rx, top + 14, theme::TEXT, 20);
  if (!app.dyns.empty()) {
    const Dynamic& d = app.dyns[app.dynFocus];
    c.text(d.user + " 的动态", rx + 70, top + 18, theme::TEXT_FAINT, 13);
    c.text(fmtCount(app.dynCommentTotal) + " 条", rightX + rightW - 76, top + 18,
           theme::TEXT_FAINT, 13);
  }
  c.hline(rx, rightX + rightW - 14, top + 46, theme::LINE);
  SDL_Rect rv{rightX + 8, top + 52, rightW - 16, bottom - top - 60};
  c.setClip(rv);
  int ry = rv.y + 6 - app.dynCommentScroll;
  if ((app.dynCommentLoading || app.dynCommentPending) && app.dynComments.empty()) {
    c.text("正在加载评论…", rx, rv.y + 6, theme::TEXT_FAINT, 16);
  } else if (app.dynComments.empty()) {
    c.text(app.dynCommentErr.empty() ? "暂无评论" : app.dynCommentErr, rx, rv.y + 6,
           theme::TEXT_FAINT, 16);
  } else {
    const int textW = dynCommentTextW();
    for (int i = 0; i < (int)app.dynComments.size(); ++i) {
      const Comment& cm = app.dynComments[i];
      int lines = commentLines(c, cm.text, textW, &cm.emotes);
      int h = commentHeight(c, cm, textW, cm.expanded);
      if (ry + h < rv.y) { ry += h; continue; }
      if (ry > rv.y + rv.h) break;
      bool sel = i == app.dynCommentCursor;
      SDL_Rect row{rightX + 8, ry - 4, rightW - 16, h};
      if (sel) {
        c.roundRect(row, 12, theme::SURFACE2);
        c.roundRectOutline(row, 12, 1, theme::withAlpha(theme::ACCENT, 150));
      }
      SDL_Rect av{rightX + 26, ry + 10, 40, 40};
      if (SDL_Texture* face = commentAvatar(app, cm.avatar, 40)) {
        c.drawImageCover(face, av);
      } else {
        c.circle(av.x + 20, av.y + 20, 20, hsv(i * 67 + 20, 0.4f, 0.5f));
        c.textCenter(cm.user.empty() ? "?" : std::string(1, cm.user[0]), av.x + 20,
                     av.y + 10, theme::TEXT, 17);
      }
      int nx = rightX + 78;
      c.text(cm.user, nx, ry + 4, theme::TEXT_DIM, 16);
      if (cm.level > 0) {
        int nw = c.measure(cm.user, 16);
        std::string lv = "Lv" + std::to_string(cm.level);
        int lw = c.measure(lv, 11) + 10;
        SDL_Rect lb{nx + nw + 8, ry + 4, lw, 18};
        c.roundRect(lb, 5, theme::withAlpha(theme::ACCENT, 55));
        c.textCenter(lv, lb.x + lb.w / 2, lb.y + 1, theme::ACCENT, 11);
      }
      if (!cm.time.empty())
        c.textRight(cm.time, rightX + rightW - 28, ry + 4, theme::TEXT_FAINT, 14);
      drawRichText(app, cm.text, cm.emotes, nx, ry + 32, textW, 26, 18, theme::TEXT, 1000);
      std::string foot = "赞 " + fmtCount(cm.like);
      if (cm.replies > 0) {
        foot += "   ·   回复 " + fmtCount(cm.replies);
        foot += cm.expanded ? "   收起 ‹" : "   展开 ›";
      }
      c.text(foot, nx, ry + 32 + lines * 26 + 4, theme::TEXT_FAINT, 15);
      if (cm.expanded) {
        int cy = ry + 32 + lines * 26 + 30;
        if (cm.children.empty() && cm.subLoading) {
          c.text("正在加载回复…", nx + 10, cy, theme::TEXT_FAINT, 15);
        }
        int pageStart = cm.subPage * kSubPageSize;
        int pageEnd = std::min((int)cm.children.size(), pageStart + kSubPageSize);
        for (int si = pageStart; si < pageEnd; ++si) {
          const Comment& sub = cm.children[si];
          int sl = commentLines(c, sub.text, textW - 42, &sub.emotes);
          if (SDL_Texture* sf = commentAvatar(app, sub.avatar, 24)) {
            c.drawImageCover(sf, SDL_Rect{nx + 6, cy + 2, 24, 24});
          } else {
            c.circle(nx + 18, cy + 14, 12, hsv(i * 31 + 90, 0.35f, 0.45f));
          }
          c.text(sub.user, nx + 38, cy - 2, theme::TEXT_DIM, 14);
          if (sub.level > 0) {
            int sw = c.measure(sub.user, 14);
            std::string lv = "Lv" + std::to_string(sub.level);
            c.text(lv, nx + 44 + sw, cy - 1, theme::ACCENT, 11);
          }
          drawRichText(app, sub.text, sub.emotes, nx + 38, cy + 18, textW - 42, 22, 15,
                       theme::TEXT, 1000);
          c.text("赞 " + fmtCount(sub.like), nx + 38, cy + 18 + sl * 22 - 4,
                 theme::TEXT_FAINT, 12);
          cy += 12 + sl * 22 + 38;
        }
        int pages = subPageTotal(cm);
        if (cm.subLoading && pageStart >= (int)cm.children.size())
          c.text("正在加载回复…", nx + 38, cy + 2, theme::TEXT_FAINT, 15);
        if (pages > 1)
          c.text("楼中楼 " + std::to_string(cm.subPage + 1) + "/" + std::to_string(pages) +
                     " · L2/R2 楼中楼翻页",
                 nx + 38, cy + 2, theme::TEXT_FAINT, 14);
      }
      ry += h;
    }
  }
  c.clearClip();

  if (app.dynShowImage && !app.dyns.empty()) {
    const Dynamic& d = app.dyns[app.dynFocus];
    const DynImage* im = nullptr;
    if (app.dynImage >= 0 && app.dynImage < (int)d.images.size()) im = &d.images[app.dynImage];
    SDL_Rect lens{0, PANEL, W, PANEL};
    c.setClip(lens);
    c.rect(lens, SDL_Color{0, 0, 0, 238});
    if (im) {
      ensureRawImage(app, im->url);
      std::string ip = rawImagePath(app.paths, im->url);
      if (SDL_Texture* tx = c.image(ip, "dynbig:" + ip, 1600)) {
        int iw = 0, ih = 0;
        SDL_QueryTexture(tx, nullptr, nullptr, &iw, &ih);
        int maxW = W - 80, maxH = PANEL - MODE_H - 96;
        if (iw > 0 && ih > 0 && ih > iw) {
          // 竖图/9:16：顺时针旋转 90° 后按横屏适配
          double scale = std::min((double)maxW / ih, (double)maxH / iw);
          int dw = (int)std::lround(iw * scale);
          int dh = (int)std::lround(ih * scale);
          SDL_Rect dst{(W - dw) / 2, PANEL + (PANEL - MODE_H - dh) / 2, dw, dh};
          c.drawImageRotated(tx, dst, 90.0);
        } else {
          int tw = maxW, th = maxW * 3 / 4;
          if (iw > 0 && ih > 0) {
            th = tw * ih / iw;
            if (th > maxH) { th = maxH; tw = th * iw / ih; }
          }
          SDL_Rect dst{(W - tw) / 2, PANEL + (PANEL - MODE_H - th) / 2, tw, th};
          c.drawImage(tx, dst);
        }
      } else {
        c.textCenter("大图加载中…", W / 2, PANEL + PANEL / 2, theme::TEXT, 22);
      }
    }
    c.textCenter("B 返回   ·   左右切换图片", W / 2, BOTTOM - 36, theme::TEXT_DIM, 16);
    c.clearClip();
  }
}

void drawPlayer(App& app, bool skipComments = false, bool skipProgress = false) {
  Canvas& c = app.canvas;
  c.rect(SDL_Rect{0, PANEL, W, PANEL}, theme::BG);

  // 返回
  drawChevron(c, 38, PANEL + 30, 22, theme::TEXT_DIM, true);
  c.paragraph(app.cur.title, 64, PANEL + 22, 392, 40, theme::TEXT, 30, 2);
  c.textEllipsis(app.cur.up + "  ·  " + app.cur.meta, 66, PANEL + 100, 390, theme::TEXT_FAINT, 18);
  if (!skipProgress) {
    if (app.vid.active() && app.showStats) {
      char sbuf[160];
      snprintf(sbuf, sizeof(sbuf), "FPS %.0f · CACHE %.1fM/s (%.0fs) · BIT %.1fM · DROP %lld",
               app.vid.fps > 0.5 ? app.vid.fps : app.playInfo.fps,
               app.vid.cacheSpeed / 1048576.0, app.vid.cacheDur,
               sourceBitrate(app) / 1000000.0, app.vid.drops);
      c.textEllipsis(sbuf, 66, PANEL + 122, 390, theme::TEXT_DIM, 13);
    }

    // 进度
    int bx = 24, by = PANEL + 152, bw = 432;
    c.roundRect(SDL_Rect{bx, by, bw, 8}, 4, theme::SURFACE3);
    double ratio = app.dur > 0 ? app.pos / app.dur : 0;
    ratio = std::max(0.0, std::min(1.0, ratio));
    if (ratio > 0) c.roundRect(SDL_Rect{bx, by, static_cast<int>(bw * ratio), 8}, 4, theme::ACCENT);
    c.circle(bx + static_cast<int>(bw * ratio), by + 4, 8, WHITE);
    c.text(fmtTime(app.pos), bx, by + 16, theme::TEXT_DIM, 16);
    c.textRight(fmtTime(app.dur), bx + bw, by + 16, theme::TEXT_DIM, 16);
  }

  // 传输键
  int cy = PANEL + 236;
  int centers[5] = {64, 152, 240, 328, 416};
  for (int i = 0; i < 5; ++i) {
    bool focused = app.zone == Zone::PlayerTransport && app.playerFocus == i;
    if (i == 2) {
      c.circle(centers[i], cy, 34, theme::ACCENT);
      if (app.playing) kit::iconPause(c, centers[i], cy, 28, WHITE);
      else kit::iconPlay(c, centers[i], cy, 28, WHITE);
    } else {
      c.circle(centers[i], cy, 26, theme::SURFACE2);
      if (i == 0) kit::iconPrev(c, centers[i], cy, 22, theme::TEXT);
      if (i == 1) c.textCenter("-10", centers[i], cy - 11, theme::TEXT, 19);
      if (i == 3) c.textCenter("+10", centers[i], cy - 11, theme::TEXT, 19);
      if (i == 4) kit::iconNext(c, centers[i], cy, 22, theme::TEXT);
    }
    if (focused) {
      c.circleOutline(centers[i], cy, i == 2 ? 40 : 32, 2, WHITE);
    }
  }

  // 左下列表改成播放设置：清晰度/倍速/弹幕/音量
  int sy = PANEL + 300;
  c.hline(24, 456, sy, theme::LINE);
  c.text("播放设置", 24, sy + 12, theme::TEXT_DIM, 18);
  drawDpadIcon(c, 384, sy + 14, 13, theme::TEXT_FAINT);
  c.text("调整", 401, sy + 14, theme::TEXT_FAINT, 14);
  const std::vector<int> visQual = visibleQualities(app);
  const int qualW = qualityButtonWidth(static_cast<int>(visQual.size()));
  static const double rates[] = {0.75, 1.0, 1.25, 1.5, 2.0};
  const char* rateLabels[] = {"0.75×", "1.0×", "1.25×", "1.5×", "2.0×"};
  for (int row = 0; row < 5; ++row) {
    int ry = sy + 46 + row * 72;
    bool rowFocus = app.zone == Zone::PlayerSettings && app.playerSettingRow == row;
    if (rowFocus) {
      SDL_Rect rr{16, ry - 6, 440, 66};
      c.roundRect(rr, 10, theme::withAlpha(theme::ACCENT, 16));
      c.roundRectOutline(rr, 10, 1, theme::withAlpha(theme::ACCENT, 90));
    }
    static const char* labels[] = {"清晰度", "倍速", "弹幕", "音量", "弹幕区域"};
    c.text(labels[row], 24, ry + 19, rowFocus ? theme::TEXT : theme::TEXT_DIM, 17);
    int cx = 108;
    if (row == 0) {
      for (int q : visQual) {
        SDL_Rect b{cx, ry + 8, qualW, 40};
        bool on = app.quality == q;
        c.roundRect(b, 10, on ? theme::ACCENT : theme::SURFACE2);
        c.textCenter(qualityLabel(q), b.x + b.w / 2, b.y + 11,
                     on ? theme::BG : theme::TEXT_DIM, visQual.size() >= 6 ? 12 : 14);
        cx += qualW + 4;
      }
      if (app.quality == 5 && app.playInfo.autoDowngraded) {
        char note[160];
        std::snprintf(note, sizeof(note), "4K码率为%.1fMbps，为保证流畅自动降档至%s",
                      app.playInfo.auto4kBandwidth / 1e6, qnName(app.playInfo.qn));
        c.text(note, 24, ry + 50, theme::TEXT_DIM, 12);
      }
    } else if (row == 1) {
      bool anyLimited = false;
      for (int i = 0; i < 5; ++i) {
        int w = 62;
        SDL_Rect b{cx, ry + 8, w, 40};
        bool on = std::abs(app.playRate - rates[i]) < 0.01;
        bool limited = rates[i] > maxRateForStream(app) + 0.001;
        anyLimited = anyLimited || limited;
        c.roundRect(b, 10, on ? (limited ? theme::withAlpha(theme::ERR, 30) : theme::ACCENT)
                              : theme::SURFACE2);
        if (on && limited) c.roundRectOutline(b, 10, 1, theme::ERR);
        c.textCenter(rateLabels[i], b.x + b.w / 2, b.y + 10,
                     limited ? theme::ERR : (on ? theme::BG : theme::TEXT_DIM), 15);
        cx += w + 6;
      }
      if (anyLimited)
        c.text("性能受限：红色倍速视频会落后于音频，谨慎开启。", 24, ry + 54,
               theme::ERR, 12);
    } else if (row == 2) {
      const char* opts[] = {"开", "关"};
      for (int i = 0; i < 2; ++i) {
        SDL_Rect b{cx, ry + 8, 76, 40};
        bool on = (i == 0) == app.danmaku;
        c.roundRect(b, 10, on ? theme::ACCENT : theme::SURFACE2);
        c.textCenter(opts[i], b.x + b.w / 2, b.y + 10, on ? theme::BG : theme::TEXT_DIM, 16);
        cx += 82;
      }
    } else if (row == 3) {
      int trackX = 112, trackW = 280;
      c.roundRect(SDL_Rect{trackX, ry + 24, trackW, 8}, 4, theme::SURFACE3);
      int fill = trackW * std::clamp(app.volume, 0, 100) / 100;
      if (fill > 0) c.roundRect(SDL_Rect{trackX, ry + 24, fill, 8}, 4, theme::ACCENT);
      c.circle(trackX + fill, ry + 28, 9, WHITE);
      char vb[32];
      std::snprintf(vb, sizeof(vb), "%d%%", app.volume);
      c.textRight(vb, 452, ry + 16, rowFocus ? theme::TEXT : theme::TEXT_DIM, 17);
    } else {
      static const int areas[] = {10, 25, 50, 75, 100};
      for (int i = 0; i < 5; ++i) {
        int w = 52;
        SDL_Rect b{cx, ry + 8, w, 40};
        bool on = app.danmakuArea == areas[i];
        c.roundRect(b, 9, on ? theme::ACCENT : theme::SURFACE2);
        char lb[16];
        std::snprintf(lb, sizeof(lb), "%d%%", areas[i]);
        c.textCenter(lb, b.x + b.w / 2, b.y + 10, on ? theme::BG : theme::TEXT_DIM, 15);
        cx += w + 6;
      }
    }
  }

  // 右栏
  SDL_Rect panel{476, PANEL + 24, 528, 684};
  c.roundRect(panel, 20, theme::SURFACE);
  const char* tabs[] = {"简介", "评论", "分P", "推荐"};
  int tw = panel.w / 4;
  for (int i = 0; i < 4; ++i) {
    int tx = panel.x + i * tw;
    bool on = app.rightTab == i;
    bool focused = app.zone == Zone::PlayerTabs && app.playerFocus == 10 + i;
    if (focused) c.roundRect(SDL_Rect{tx + 6, panel.y + 8, tw - 12, 44}, 10, theme::SURFACE2);
    c.textCenter(tabs[i], tx + tw / 2, panel.y + 16, on ? theme::ACCENT : theme::TEXT_DIM, 19);
    if (on) c.roundRect(SDL_Rect{tx + tw / 2 - 16, panel.y + 48, 32, 3}, 2, theme::ACCENT);
  }
  c.hline(panel.x + 16, panel.x + panel.w - 16, panel.y + 56, theme::LINE);

  int viewH = panel.h - 82 - (app.rightTab == RT_COMMENTS ? 52 : 0);
  SDL_Rect view{panel.x + 16, panel.y + 66, panel.w - 32, viewH};
  if (app.rightTab == RT_ABOUT) {
    drawAboutTab(app, panel, view);
  } else {
    c.setClip(view);
    if (app.rightTab == RT_COMMENTS) {
    if (!skipComments) {
      int ry = view.y + 8 - app.bodyScroll;
      int textW = panel.w - 94;
      if (app.detail.loading || app.tabCommentsLoading) {
        c.text("正在加载评论…", panel.x + 20, view.y + 8, theme::TEXT_FAINT, 18);
      } else if (app.detail.comments.empty()) {
        c.text(app.detail.commentErr.empty() ? "暂无评论" : ("评论加载失败：" + app.detail.commentErr),
               panel.x + 20, view.y + 8, theme::TEXT_FAINT, 18);
      } else {
        app.commentCursor = clampInt(app.commentCursor, 0,
                                     (int)app.detail.comments.size() - 1);
        for (int i = 0; i < static_cast<int>(app.detail.comments.size()); ++i) {
          const Comment& cm = app.detail.comments[i];
          int lines = commentLines(c, cm.text, textW, &cm.emotes);
          int h = commentHeight(c, cm, textW, cm.expanded);
          if (ry + h < view.y) { ry += h; continue; }
          if (ry > view.y + view.h) break;
          bool sel = i == app.commentCursor;
          SDL_Rect row{view.x + 2, ry - 4, view.w - 4, h};
          if (sel) {
            c.roundRect(row, 12, theme::SURFACE2);
            c.roundRectOutline(row, 12, 2, theme::ACCENT);
          }
          // 真实头像；未下载完时退回首字圆形占位
          SDL_Rect av{panel.x + 26, ry + 10, 40, 40};
          if (SDL_Texture* face = commentAvatar(app, cm.avatar, 40)) {
            c.drawImageCover(face, av);
          } else {
            c.circle(av.x + 20, av.y + 20, 20, hsv(i * 67 + 20, 0.4f, 0.5f));
            c.textCenter(cm.user.empty() ? "?" : std::string(1, cm.user[0]), av.x + 20,
                         av.y + 10, theme::TEXT, 17);
          }
          int nx = panel.x + 78;
          c.text(cm.user, nx, ry + 4, theme::TEXT_DIM, 16);
          if (cm.level > 0) {
            int nw = c.measure(cm.user, 16);
            std::string lv = "Lv" + std::to_string(cm.level);
            int lw = c.measure(lv, 11) + 10;
            SDL_Rect lb{nx + nw + 8, ry + 4, lw, 18};
            c.roundRect(lb, 5, theme::withAlpha(theme::ACCENT, 55));
            c.textCenter(lv, lb.x + lb.w / 2, lb.y + 1, theme::ACCENT, 11);
          }
          if (!cm.time.empty())
            c.textRight(cm.time, panel.x + panel.w - 30, ry + 4, theme::TEXT_FAINT, 14);
          drawRichText(app, cm.text, cm.emotes, nx, ry + 32, textW, 26, 18, theme::TEXT, 1000);
          std::string foot = "赞 " + fmtCount(cm.like);
          if (cm.replies > 0) {
            foot += "   ·   回复 " + fmtCount(cm.replies);
            foot += cm.expanded ? "   收起 ‹" : "   展开 ›";
          }
          c.text(foot, nx, ry + 32 + lines * 26 + 4, theme::TEXT_FAINT, 15);
          if (cm.expanded) {
            // 主评论点赞行占 30px；楼中楼从这条点赞行下方开始，避免和“赞”贴在一起
            int cy = ry + 32 + lines * 26 + 30;
            if (cm.children.empty() && cm.subLoading) {
              c.text("正在加载回复…", nx + 10, cy, theme::TEXT_FAINT, 15);
            }
            int pageStart = cm.subPage * kSubPageSize;
            int pageEnd = std::min((int)cm.children.size(), pageStart + kSubPageSize);
            for (int si = pageStart; si < pageEnd; ++si) {
              const Comment& sub = cm.children[si];
              int sl = commentLines(c, sub.text, textW - 42, &sub.emotes);
              if (SDL_Texture* sf = commentAvatar(app, sub.avatar, 24)) {
                c.drawImageCover(sf, SDL_Rect{nx + 6, cy + 2, 24, 24});
              } else {
                c.circle(nx + 18, cy + 14, 12, hsv(i * 31 + 90, 0.35f, 0.45f));
              }
              c.text(sub.user, nx + 38, cy - 2, theme::TEXT_DIM, 14);
              if (sub.level > 0) {
                int sw = c.measure(sub.user, 14);
                std::string lv = "Lv" + std::to_string(sub.level);
                c.text(lv, nx + 44 + sw, cy - 1, theme::ACCENT, 11);
              }
              drawRichText(app, sub.text, sub.emotes, nx + 38, cy + 18, textW - 42, 22, 15,
                           theme::TEXT, 1000);
              c.text("赞 " + fmtCount(sub.like), nx + 38, cy + 18 + sl * 22 - 4,
                     theme::TEXT_FAINT, 12);
              cy += 12 + sl * 22 + 38;
            }
            int pages = subPageTotal(cm);
            if (cm.subLoading && pageStart >= (int)cm.children.size())
              c.text("正在加载回复…", nx + 38, cy + 2, theme::TEXT_FAINT, 15);
            if (pages > 1)
              c.text("楼中楼 " + std::to_string(cm.subPage + 1) + "/" + std::to_string(pages) +
                         " · L2/R2 楼中楼翻页",
                     nx + 38, cy + 2, theme::TEXT_FAINT, 14);
          }
          ry += h;
        }
      }
      }
  } else if (app.rightTab == RT_RELATED) {
      const auto& rec = app.detail.related;
      if (app.detail.loading || app.tabRelatedLoading) {
        c.text("正在加载推荐…", panel.x + 16, view.y + 8, theme::TEXT_FAINT, 18);
      } else if (rec.empty()) {
        c.text("暂无相关推荐", panel.x + 16, view.y + 8, theme::TEXT_FAINT, 18);
      }
      for (int i = 0; i < static_cast<int>(rec.size()); ++i) {
        int iy = view.y + 6 + i * 82 - app.rightScroll;
        if (iy + 82 < view.y || iy > view.y + view.h) continue;
        // Recommendations are touch-scroll/tap only; no keyboard cursor highlight.
        SDL_Rect cov{panel.x + 16, iy, 116, 66};
        drawCardCover(app, cov, rec[i], false);
        c.paragraph(rec[i].title, panel.x + 144, iy + 2, panel.w - 164, 24, theme::TEXT, 17, 2);
        c.textEllipsis(rec[i].up, panel.x + 144, iy + 52, panel.w - 164, theme::TEXT_FAINT, 15);
      }
    } else {
      if (app.detail.parts.empty()) {
        c.text(app.detail.loading ? "正在加载…" : "暂无分P信息", panel.x + 16, view.y + 8,
               theme::TEXT_FAINT, 18);
      }
      for (int i = 0; i < static_cast<int>(app.detail.parts.size()); ++i) {
        int iy = view.y + 6 + i * 62 - app.rightScroll;
        if (iy + 62 < view.y || iy > view.y + view.h) continue;
        bool on = i == app.detail.pageIndex;
        bool sel = i == app.rightCursor;
        // Keep the outline inside the right-panel clip: the comment row uses
        // view.w - 4, which is panel.w - 36 here.
        SDL_Rect r{panel.x + 18, iy, panel.w - 36, 54};
        if (on || sel) c.roundRect(r, 12, theme::SURFACE2);
        if (sel) c.roundRectOutline(r, 12, 2, theme::ACCENT);
        c.text("P" + std::to_string(i + 1), panel.x + 28, iy + 14,
               on ? theme::ACCENT : theme::TEXT_DIM, 19);
        c.textEllipsis(app.detail.parts[i].title, panel.x + 72, iy + 15, panel.w - 150,
                       on ? theme::TEXT : theme::TEXT_DIM, 18);
        c.textRight(fmtTime(app.detail.parts[i].duration), panel.x + panel.w - 28, iy + 15,
                    theme::TEXT_FAINT, 16);
      }
    }
    c.clearClip();
  }
  if (app.rightTab == RT_COMMENTS &&
      (app.commentHasMore || app.commentLoadingMore)) {
    SDL_Rect more{panel.x + 16, panel.y + panel.h - 54, panel.w - 32, 40};
    c.roundRect(more, 12, theme::SURFACE2);
    std::string label;
    if (app.commentLoadingMore) {
      label = "正在加载更多评论…";
    } else {
      label = "加载更多评论";
      if (app.detail.commentTotal > 0)
        label += "（" + std::to_string((int)app.detail.comments.size()) + "/" +
                 std::to_string(app.detail.commentTotal) + "）";
      label += "  ›";
    }
    c.textCenter(label, more.x + more.w / 2, more.y + 9, theme::TEXT_DIM, 17);
  }

  const char* selHint = app.rightTab == RT_ABOUT ? "操作/关注"
                        : (app.rightTab == RT_COMMENTS ? "展开评论" : "播放视频");
  std::vector<std::pair<std::string, std::string>> hints = {
      {"D-PAD", "左侧功能区"}, {"A", "播放/暂停"}, {"B", "返回"}, {"X", "弹幕"},
      {"L1/R1", "右栏"}};
  // Parts are selected directly by tapping a row; do not advertise a SELECT action there.
  // Parts and recommendations are touch-selected only; no SELECT action.
  if (app.rightTab != RT_PARTS && app.rightTab != RT_RELATED)
    hints.push_back({"SELECT", selHint});
  if (app.rightTab == RT_COMMENTS) hints.push_back({"L2/R2", "楼中楼翻页"});
  drawModeBar(app, hints, "", 4);
}

static SDL_Texture* playerCommentLayerTexture(App& app) {
  Canvas& c = app.canvas;
  const auto& comments = app.detail.comments;
  if (comments.empty()) {
    app.glesCardsLayer = GlesLayer{};
    return nullptr;
  }
  const int panelX = 476, panelW = 528;
  const int textW = panelW - 94;
  int totalH = 8;
  std::string key = std::to_string((int)app.zone) + "|" + std::to_string(app.commentCursor);
  for (int i = 0; i < (int)comments.size(); ++i) {
    const Comment& cm = comments[i];
    int h = commentHeight(c, cm, textW, cm.expanded);
    totalH += h;
    key += "|" + cm.user + "|" + cm.text + "|" + std::to_string(cm.like) +
           "|" + std::to_string(cm.expanded) + "|" + std::to_string(cm.subPage);
    for (const auto& sub : cm.children) key += "|" + sub.user + "|" + sub.text;
    if (totalH > 4096) break;
  }
  totalH = std::min(totalH, 4096);
  static SDL_Texture* tex = nullptr;
  static int texH = 0;
  static std::string texKey;
  if (!tex || key != texKey || totalH != texH) {
    if (tex) { SDL_DestroyTexture(tex); tex = nullptr; }
    tex = SDL_CreateTexture(c.renderer(), SDL_PIXELFORMAT_ARGB8888,
                            SDL_TEXTUREACCESS_TARGET, 1024, totalH);
    if (tex) {
      SDL_Texture* prev = SDL_GetRenderTarget(c.renderer());
      SDL_RenderSetClipRect(c.renderer(), nullptr);
      SDL_SetRenderTarget(c.renderer(), tex);
      SDL_SetRenderDrawBlendMode(c.renderer(), SDL_BLENDMODE_NONE);
      SDL_SetRenderDrawColor(c.renderer(), 0, 0, 0, 0);
      SDL_RenderClear(c.renderer());
      SDL_SetRenderDrawBlendMode(c.renderer(), SDL_BLENDMODE_BLEND);
      int ry = 8;
      for (int i = 0; i < (int)comments.size(); ++i) {
        const Comment& cm = comments[i];
        int lines = commentLines(c, cm.text, textW, &cm.emotes);
        int h = commentHeight(c, cm, textW, cm.expanded);
        if (ry + h > totalH) break;
        bool sel = i == app.commentCursor;
        SDL_Rect row{panelX + 18, ry - 4, panelW - 36, h};
        if (sel) {
          c.roundRect(row, 12, theme::SURFACE2);
          c.roundRectOutline(row, 12, 2, theme::ACCENT);
        }
        SDL_Rect av{panelX + 26, ry + 10, 40, 40};
        if (SDL_Texture* face = commentAvatar(app, cm.avatar, 40)) {
          c.drawImageCover(face, av);
        } else {
          c.circle(av.x + 20, av.y + 20, 20, hsv(i * 67 + 20, 0.4f, 0.5f));
          c.textCenter(cm.user.empty() ? "?" : std::string(1, cm.user[0]), av.x + 20,
                       av.y + 10, theme::TEXT, 17);
        }
        int nx = panelX + 78;
        c.text(cm.user, nx, ry + 4, theme::TEXT_DIM, 16);
        if (cm.level > 0) {
          int nw = c.measure(cm.user, 16);
          std::string lv = "Lv" + std::to_string(cm.level);
          int lw = c.measure(lv, 11) + 10;
          SDL_Rect lb{nx + nw + 8, ry + 4, lw, 18};
          c.roundRect(lb, 5, theme::withAlpha(theme::ACCENT, 55));
          c.textCenter(lv, lb.x + lb.w / 2, lb.y + 1, theme::ACCENT, 11);
        }
        if (!cm.time.empty())
          c.textRight(cm.time, panelX + panelW - 30, ry + 4, theme::TEXT_FAINT, 14);
        drawRichText(app, cm.text, cm.emotes, nx, ry + 32, textW, 26, 18, theme::TEXT, 1000);
        std::string foot = "赞 " + fmtCount(cm.like);
        if (cm.replies > 0) {
          foot += "   ·   回复 " + fmtCount(cm.replies);
          foot += cm.expanded ? "   收起 ‹" : "   展开 ›";
        }
        c.text(foot, nx, ry + 32 + lines * 26 + 4, theme::TEXT_FAINT, 15);
        if (cm.expanded) {
          int cy = ry + 32 + lines * 26 + 30;
          if (cm.children.empty() && cm.subLoading)
            c.text("正在加载回复…", nx + 10, cy, theme::TEXT_FAINT, 15);
          int pageStart = cm.subPage * kSubPageSize;
          int pageEnd = std::min((int)cm.children.size(), pageStart + kSubPageSize);
          for (int si = pageStart; si < pageEnd; ++si) {
            const Comment& sub = cm.children[si];
            int sl = commentLines(c, sub.text, textW - 42, &sub.emotes);
            if (SDL_Texture* sf = commentAvatar(app, sub.avatar, 24))
              c.drawImageCover(sf, SDL_Rect{nx + 6, cy + 2, 24, 24});
            else
              c.circle(nx + 18, cy + 14, 12, hsv(i * 31 + 90, 0.35f, 0.45f));
            c.text(sub.user, nx + 38, cy - 2, theme::TEXT_DIM, 14);
            if (sub.level > 0) {
              int sw = c.measure(sub.user, 14);
              c.text("Lv" + std::to_string(sub.level), nx + 44 + sw, cy - 1, theme::ACCENT, 11);
            }
            drawRichText(app, sub.text, sub.emotes, nx + 38, cy + 18, textW - 42, 22, 15,
                         theme::TEXT, 1000);
            c.text("赞 " + fmtCount(sub.like), nx + 38, cy + 18 + sl * 22 - 4,
                   theme::TEXT_FAINT, 12);
            cy += 12 + sl * 22 + 38;
          }
        }
        ry += h;
      }
      SDL_SetRenderTarget(c.renderer(), prev);
      SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
      if (getenv("BILIRGDS_GLES_LAYERS") || getenv("BILIRGDS_GLES_COMPOSITE"))
        readTextureLayer(c, tex, 1024, totalH, app.glesCardsLayer);
      texH = totalH;
      texKey = key;
    }
  }
  return tex;
}

static SDL_Texture* playerProgressLayerTexture(App& app) {
  Canvas& c = app.canvas;
  static SDL_Texture* tex = nullptr;
  static std::string key;
  char kb[192];
  std::snprintf(kb, sizeof kb, "%d|%d|%d|%d|%d|%d|%lld", (int)app.pos, (int)app.dur,
                app.vid.active() ? 1 : 0, app.showStats ? 1 : 0, (int)app.vid.fps,
                (int)app.vid.cacheSpeed, (long long)app.vid.drops);
  std::string nk = kb;
  if (!tex || nk != key) {
    if (!tex) tex = SDL_CreateTexture(c.renderer(), SDL_PIXELFORMAT_ARGB8888,
                                      SDL_TEXTUREACCESS_TARGET, 1024, 768);
    if (tex) {
      SDL_Texture* prev = SDL_GetRenderTarget(c.renderer());
      SDL_RenderSetClipRect(c.renderer(), nullptr);
      SDL_SetRenderTarget(c.renderer(), tex);
      SDL_SetRenderDrawBlendMode(c.renderer(), SDL_BLENDMODE_NONE);
      SDL_SetRenderDrawColor(c.renderer(), 0, 0, 0, 0);
      SDL_RenderClear(c.renderer());
      SDL_SetRenderDrawBlendMode(c.renderer(), SDL_BLENDMODE_BLEND);
      if (app.vid.active() && app.showStats) {
        char sbuf[160];
        snprintf(sbuf, sizeof(sbuf), "FPS %.0f · CACHE %.1fM/s (%.0fs) · BIT %.1fM · DROP %lld",
                 app.vid.fps > 0.5 ? app.vid.fps : app.playInfo.fps,
                 app.vid.cacheSpeed / 1048576.0, app.vid.cacheDur,
                 sourceBitrate(app) / 1000000.0, app.vid.drops);
        c.textEllipsis(sbuf, 66, PANEL + 122, 390, theme::TEXT_DIM, 13);
      }
      int bx = 24, by = PANEL + 152, bw = 432;
      c.roundRect(SDL_Rect{bx, by, bw, 8}, 4, theme::SURFACE3);
      double ratio = app.dur > 0 ? app.pos / app.dur : 0;
      ratio = std::max(0.0, std::min(1.0, ratio));
      if (ratio > 0) c.roundRect(SDL_Rect{bx, by, (int)(bw * ratio), 8}, 4, theme::ACCENT);
      c.circle(bx + (int)(bw * ratio), by + 4, 8, WHITE);
      c.text(fmtTime(app.pos), bx, by + 16, theme::TEXT_DIM, 16);
      c.textRight(fmtTime(app.dur), bx + bw, by + 16, theme::TEXT_DIM, 16);
      SDL_SetRenderTarget(c.renderer(), prev);
      SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
      if (getenv("BILIRGDS_GLES_LAYERS") || getenv("BILIRGDS_GLES_COMPOSITE"))
        readTextureLayer(c, tex, 1024, 768, app.glesOverlayLayer);
      key = nk;
    }
  }
  return tex;
}

static SDL_Texture* toastLayerTexture(App& app, bool loading) {
  Canvas& c = app.canvas;
  static SDL_Texture* tex = nullptr;
  static std::string key;
  std::string nk = (app.toastOn() ? app.toast : "") + "|" + (loading ? "1" : "0");
  if (!tex) tex = SDL_CreateTexture(c.renderer(), SDL_PIXELFORMAT_ARGB8888,
                                    SDL_TEXTUREACCESS_TARGET, 1024, 768);
  if (!tex) return nullptr;
  if (nk != key) {
    SDL_Texture* prev = SDL_GetRenderTarget(c.renderer());
    SDL_RenderSetClipRect(c.renderer(), nullptr);
    SDL_SetRenderTarget(c.renderer(), tex);
    SDL_SetRenderDrawBlendMode(c.renderer(), SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(c.renderer(), 0, 0, 0, 0);
    SDL_RenderClear(c.renderer());
    SDL_SetRenderDrawBlendMode(c.renderer(), SDL_BLENDMODE_BLEND);
    if (app.toastOn()) {
      int tw = c.measure(app.toast, 20) + 44;
      int x = (W - tw) / 2;
      int y = MODE_Y - 66;
      c.roundRect(SDL_Rect{x, y, tw, 46}, 23, theme::SURFACE3);
      c.roundRectOutline(SDL_Rect{x, y, tw, 46}, 23, 1, theme::LINE);
      c.textCenter(app.toast, W / 2, y + 10, theme::TEXT, 20);
    }
    if (loading) {
      SDL_Rect pill{W / 2 - 70, BOTTOM - 46, 140, 34};
      c.roundRect(pill, 17, theme::withAlpha(theme::BG, 220));
      c.textCenter("加载更多…", W / 2, pill.y + 8, theme::TEXT_DIM, 17);
    }
    SDL_SetRenderTarget(c.renderer(), prev);
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    if (getenv("BILIRGDS_GLES_LAYERS") || getenv("BILIRGDS_GLES_COMPOSITE"))
      readTextureLayer(c, tex, 1024, 768, app.glesOverlayLayer);
    key = nk;
  }
  return tex;
}

// ---------------------------------------------------------------- 浮层
void drawQuality(App& app) {
  Canvas& c = app.canvas;
  c.rect(SDL_Rect{0, PANEL, W, PANEL}, theme::withAlpha(BLACK, 170));
  SDL_Rect p{282, PANEL + 100, 460, 560};
  c.roundRect(p, 22, theme::SURFACE);
  c.roundRectOutline(p, 22, 1, theme::LINE);
  c.text("清晰度", p.x + 28, p.y + 24, theme::TEXT, 26);
  c.text("按 A 选择 · B 关闭", p.x + p.w - 170, p.y + 30, theme::TEXT_FAINT, 16);
  const std::vector<int> opts = visibleQualities(app);
  if (app.qualityFocus < 0 || app.qualityFocus >= static_cast<int>(opts.size()))
    app.qualityFocus = 0;
  static const char* notes[] = {
      "自动 · 4K 码率 <4M 用 4K，否则 1080P60",
      "硬解 · HEVC 优先 · 可能掉帧",
      "硬解 · rkmpp 零拷贝", "硬解 · rkmpp 零拷贝",
      "硬解 · rkmpp 零拷贝", "硬解 · rkmpp 零拷贝"};
  for (int i = 0; i < static_cast<int>(opts.size()); ++i) {
    SDL_Rect r{p.x + 20, p.y + 74 + i * 76, p.w - 40, 64};
    bool focused = app.qualityFocus == i;
    c.roundRect(r, 14, focused ? theme::SURFACE2 : theme::SURFACE);
    if (focused) focusRing(c, r, 14);
    c.text(qualityLabel(opts[i]), r.x + 20, r.y + 12,
           opts[i] == app.quality ? theme::ACCENT : theme::TEXT, 22);
    c.text(notes[opts[i]], r.x + 20, r.y + 40, theme::TEXT_FAINT, 15);
    if (opts[i] == app.quality) c.circle(r.x + r.w - 30, r.y + 32, 8, theme::ACCENT);
  }
}

struct KbKey {
  std::string label;
  int code;  // 0 字符 1 空格 2 退格 3 确定
  int w;
};

std::vector<std::vector<KbKey>> kbRows() {
  std::vector<std::vector<KbKey>> rows;
  std::string r1 = "1234567890";
  std::string r2 = "qwertyuiop";
  std::string r3 = "asdfghjkl";
  std::string r4 = "zxcvbnm";
  for (auto* s : {&r1, &r2, &r3, &r4}) {
    std::vector<KbKey> row;
    for (char ch : *s) row.push_back({std::string(1, ch), 0, 68});
    rows.push_back(row);
  }
  rows.push_back({{"中/英", 4, 150}, {"空格", 1, 220}, {"退格", 2, 150}, {"确定", 3, 150}});
  return rows;
}

void kbGeom(int& px, int& py, std::vector<std::vector<SDL_Rect>>& rects) {
  px = 92;
  py = PANEL + 130;
  rects.clear();
  int y = py + 146;
  for (const auto& row : kbRows()) {
    int total = 0;
    for (const auto& k : row) total += k.w + 10;
    total -= 10;
    int x = px + (840 - total) / 2;
    std::vector<SDL_Rect> rr;
    for (const auto& k : row) {
      rr.push_back(SDL_Rect{x, y, k.w, 58});
      x += k.w + 10;
    }
    rects.push_back(rr);
    y += 68;
  }
}

int kbFlatIndex(int row, int col) {
  static const int counts[] = {10, 10, 9, 7, 4};
  int idx = 0;
  for (int i = 0; i < row; ++i) idx += counts[i];
  return idx + col;
}

void kbFromFlat(int flat, int& row, int& col) {
  static const int counts[] = {10, 10, 9, 7, 4};
  row = 0;
  while (row < 4 && flat >= counts[row]) {
    flat -= counts[row];
    ++row;
  }
  col = flat;
}


// ---------------------------------------------------------------- 拼音输入
void kbRefresh(App& app) {
  app.cands.clear();
  app.candSel = 0;
  if (!app.imeMode || app.pinyinBuf.empty() || !app.pinyin.ready()) return;
  app.pinyin.candidates(app.pinyinBuf, app.cands, 24);
}

void kbCommitPinyin(App& app) {
  if (app.pinyinBuf.empty()) return;
  std::string word = app.pinyinBuf;
  if (!app.cands.empty()) {
    int i = app.candSel;
    if (i < 0 || i >= static_cast<int>(app.cands.size())) i = 0;
    word = app.cands[i];
  }
  app.keyBuf += word;
  app.pinyinBuf.clear();
  app.cands.clear();
  app.candSel = 0;
}

void kbBackspace(App& app) {
  if (!app.pinyinBuf.empty()) {
    app.pinyinBuf.pop_back();
    kbRefresh(app);
    return;
  }
  if (app.keyBuf.empty()) return;
  auto cps = utf8Decode(app.keyBuf);
  if (cps.empty()) return;
  cps.pop_back();
  app.keyBuf.clear();
  for (auto cp : cps) app.keyBuf += utf8Encode(cp);
}

void kbToggleIme(App& app) {
  app.imeMode = !app.imeMode;
  app.pinyinBuf.clear();
  app.cands.clear();
  app.candSel = 0;
}

void kbActivate(App& app, int code, const std::string& label) {
  if (code == 0) {
    if (app.imeMode && label.size() == 1 &&
        ((label[0] >= 'a' && label[0] <= 'z') || (label[0] >= 'A' && label[0] <= 'Z'))) {
      app.pinyinBuf.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(label[0]))));
      kbRefresh(app);
    } else {
      app.keyBuf += label;
    }
  } else if (code == 1) {
    if (!app.pinyinBuf.empty()) kbCommitPinyin(app);
    else app.keyBuf += " ";
  } else if (code == 2) {
    kbBackspace(app);
  } else if (code == 3) {
    kbCommitPinyin(app);
    app.showKeyboard = false;
    app.query = app.keyBuf;
    runSearch(app);
  } else if (code == 4) {
    kbToggleIme(app);
  }
}

void drawKeyboard(App& app) {
  Canvas& c = app.canvas;
  c.rect(SDL_Rect{0, PANEL, W, PANEL}, theme::withAlpha(BLACK, 170));
  SDL_Rect p{64, PANEL + 96, 896, 560};
  c.roundRect(p, 24, theme::SURFACE);
  c.roundRectOutline(p, 24, 1, theme::LINE);
  c.text("搜索", p.x + 30, p.y + 22, theme::TEXT, 27);
  int tx = p.x + 30;
  if (app.keyBuf.empty() && app.pinyinBuf.empty()) {
    c.text("输入关键词…", tx, p.y + 70, theme::TEXT_FAINT, 24);
  } else {
    int pyW = app.pinyinBuf.empty() ? 0 : c.measure(app.pinyinBuf + "|", 24) + 8;
    c.textEllipsis(app.keyBuf, tx, p.y + 70, p.w - 60 - pyW,
                   theme::TEXT, 24);
    if (!app.pinyinBuf.empty()) {
      c.text(app.pinyinBuf + "|", tx + c.measure(app.keyBuf, 24) + 4, p.y + 70,
             theme::ACCENT, 24);
    }
  }
  if (app.imeMode && !app.cands.empty()) {
    char hb[32];
    std::snprintf(hb, sizeof(hb), "拼音 · %d", static_cast<int>(app.cands.size()));
    c.textRight(hb, p.x + p.w - 30, p.y + 42, theme::TEXT_FAINT, 19);
  } else {
    c.textRight(app.imeMode ? "拼音" : "英文", p.x + p.w - 30, p.y + 42,
                theme::TEXT_FAINT, 19);
  }
  c.hline(p.x + 24, p.x + p.w - 24, p.y + 116, theme::LINE);

  // 候选栏
  int cy = p.y + 130;
  if (app.imeMode && !app.pinyinBuf.empty()) {
    if (app.cands.empty()) {
      c.text("无候选 · 空格/Y 直接上屏拼音", p.x + 30, cy + 14, theme::TEXT_FAINT, 21);
    } else {
      const int perPage = 10, gap = 4;
      int page = app.candSel / perPage;
      int first = page * perPage;
      int cx = p.x + 30;
      for (int j = 0; j < perPage && first + j < static_cast<int>(app.cands.size()); ++j) {
        int i = first + j;
        const std::string& w = app.cands[i];
        bool sel = i == app.candSel;
        int cw = std::clamp(c.measure(w, 22) + 16, 44, 120);
        SDL_Rect cr{cx, cy, cw, 48};
        c.roundRect(cr, 12, sel ? theme::ACCENT_SOFT : theme::SURFACE2);
        c.roundRectOutline(cr, 12, sel ? 2 : 1, sel ? theme::ACCENT : theme::LINE);
        c.textEllipsis(w, cr.x + 8, cy + 10, cw - 16, sel ? theme::ACCENT : theme::TEXT, 22);
        cx += cw + gap;
      }

    }
  }

  int px, py;
  std::vector<std::vector<SDL_Rect>> rects;
  kbGeom(px, py, rects);
  auto rows = kbRows();
  for (size_t r = 0; r < rects.size(); ++r) {
    for (size_t k = 0; k < rects[r].size(); ++k) {
      bool focused = app.keyFocus == kbFlatIndex(static_cast<int>(r), static_cast<int>(k));
      c.roundRect(rects[r][k], 10, focused ? theme::SURFACE3 : theme::SURFACE2);
      c.roundRectOutline(rects[r][k], 10, 1, focused ? theme::ACCENT : theme::LINE);
      c.textCenter(rows[r][k].label, rects[r][k].x + rects[r][k].w / 2, rects[r][k].y + 14,
                   focused ? theme::ACCENT : theme::TEXT, rows[r][k].label.size() > 1 ? 19 : 22);
    }
  }
  c.text("A 输入 · B 退格/退出 · L1/R1 候选 · SELECT 中/英 · Y 上屏 · START 搜索",
         p.x + 30, p.y + p.h - 36, theme::TEXT_FAINT, 17);
}

void drawToast(App& app) {
  if (!app.toastOn()) return;
  Canvas& c = app.canvas;
  int tw = c.measure(app.toast, 20) + 44;
  int x = (W - tw) / 2;
  int y = MODE_Y - 66;
  c.roundRect(SDL_Rect{x, y, tw, 46}, 23, theme::SURFACE3);
  c.roundRectOutline(SDL_Rect{x, y, tw, 46}, 23, 1, theme::LINE);
  c.textCenter(app.toast, W / 2, y + 10, theme::TEXT, 20);
}

// ---------------------------------------------------------------- 导航工具
int cardCount(App& app) {
  switch (app.page) {
    case Page::Home: return static_cast<int>(app.homeCards[app.homeTab].size());
    case Page::History: return static_cast<int>(app.historyCards.size());
    case Page::Favorites: return static_cast<int>(app.favCards.size());
    case Page::Search: return static_cast<int>(app.results.size());
    default: return 0;
  }
}

void ensureGridVisible(App& app, int focus, int& scroll, int top) {
  int row = focus / COLS;
  int viewH = BOTTOM - top;
  int first = scroll / (CARD_H + GAP_Y);
  int visible = std::max(1, viewH / (CARD_H + GAP_Y));
  if (row < first) scroll = row * (CARD_H + GAP_Y);
  if (row >= first + visible) scroll = std::max(0, (row - visible + 1) * (CARD_H + GAP_Y));
  int maxScroll = std::max(0, ((cardCount(app) + COLS - 1) / COLS) * (CARD_H + GAP_Y) - viewH);
  scroll = clampInt(scroll, 0, maxScroll);
}

void openRail(App& app) {
  switch (app.rail) {
    case 0: go(app, Page::Home); break;
    case 1: go(app, Page::Dynamic); break;
    case 2: go(app, Page::Search); break;
    case 3: go(app, Page::History); break;
    case 4: go(app, Page::Favorites); break;
    case 5: go(app, Page::Settings); break;
    default: go(app, Page::Home); break;
  }
}

// ---------------------------------------------------------------- 键盘处理
bool handleKeyboard(App& app, InputState& in) {
  if (tap(in, Btn::Start)) {
    kbCommitPinyin(app);
    app.showKeyboard = false;
    app.query = app.keyBuf;
    runSearch(app);
    return true;
  }
  if (tap(in, Btn::B)) {
    if (!app.pinyinBuf.empty() || !app.keyBuf.empty()) {
      kbBackspace(app);
    } else {
      // 输入框空了：退出搜索
      app.showKeyboard = false;
      go(app, Page::Home);
    }
    app.dirty = true;
    return true;
  }
  if (tap(in, Btn::Y)) {
    kbCommitPinyin(app);
    app.dirty = true;
    return true;
  }
  if (tap(in, Btn::Select)) {
    kbToggleIme(app);
    app.dirty = true;
    return true;
  }
  if (!app.cands.empty() && (hit(in, Btn::L1) || hit(in, Btn::R1))) {
    int n = static_cast<int>(app.cands.size());
    app.candSel = (app.candSel + (tap(in, Btn::R1) ? 1 : n - 1)) % n;
    app.dirty = true;
    return true;
  }
  int row, col;
  kbFromFlat(app.keyFocus, row, col);
  static const int counts[] = {10, 10, 9, 7, 4};
  if (hit(in, Btn::Left)) {
    col = (col + counts[row] - 1) % counts[row];
  } else if (hit(in, Btn::Right)) {
    col = (col + 1) % counts[row];
  } else if (hit(in, Btn::Up)) {
    row = (row + 4) % 5;
    col = std::min(col, counts[row] - 1);
  } else if (hit(in, Btn::Down)) {
    row = (row + 1) % 5;
    col = std::min(col, counts[row] - 1);
  } else if (tap(in, Btn::A)) {
    auto rows = kbRows();
    const KbKey& k = rows[row][col];
    kbActivate(app, k.code, k.label);
  } else {
    return false;
  }
  app.keyFocus = kbFlatIndex(row, col);
  app.dirty = true;
  return true;
}

bool handleQuality(App& app, InputState& in) {
  if (tap(in, Btn::B) || tap(in, Btn::Start)) {
    app.showQuality = false;
    app.dirty = true;
    return true;
  }
  const std::vector<int> opts = visibleQualities(app);
  int n = static_cast<int>(opts.size());
  if (app.qualityFocus >= n) app.qualityFocus = 0;
  if (hit(in, Btn::Up)) app.qualityFocus = (app.qualityFocus + n - 1) % n;
  else if (hit(in, Btn::Down)) app.qualityFocus = (app.qualityFocus + 1) % n;
  else if (tap(in, Btn::A)) {
    app.quality = opts[app.qualityFocus];
    app.showQuality = false;
    app.notify(app.quality == 4 ? "已切换 4K（HEVC 优先，可能掉帧）" : (app.quality == 0 ? "已切换 1080P60（硬解）" : "已切换清晰度（rkmpp）"));
    if (app.page == Page::Player) restartPlayback(app);
  } else {
    return false;
  }
  app.dirty = true;
  return true;
}

// ---------------------------------------------------------------- 播放页辅助
// 内存紧张时只加载当前可见内容，不做额外封面/相邻 tab 预取。
bool memoryLow(App& app) {
  static long availKB = -1;
  static double at = -100;
  if (app.now - at > 2.0) {
    at = app.now;
    availKB = -1;
    std::ifstream f("/proc/meminfo");
    std::string key;
    long v = 0;
    std::string unit;
    while (f >> key >> v >> unit) {
      if (key == "MemAvailable:") {
        availKB = v;
        break;
      }
    }
  }
  return availKB >= 0 && availKB < 140 * 1024;
}

void applyRate(App& app, double rate) {
  app.playRate = rate;
  if (app.vid.active()) app.vid.setSpeed(rate);
  char b[32];
  std::snprintf(b, sizeof(b), "倍速 %.2g×", rate);
  app.notify(b);
  app.dirty = true;
}

void applyQuality(App& app, int quality) {
  if (quality < 0 || quality > 5 || quality == app.quality) return;
  app.quality = quality;
  static const char* qn[] = {"1080P60（rkmpp）", "1080P（rkmpp）", "720P60（rkmpp）",
                             "480P（rkmpp）", "4K（HEVC 优先）", "自动（按码率）"};
  app.notify(std::string("清晰度：") + qn[quality]);
  if (app.page == Page::Player) restartPlayback(app);
}

constexpr int COMMENT_VIEW_H = 684 - 82 - 52;

int commentsContentHeight(App& app) {
  int textW = 528 - 94;
  int h = 8;
  for (const Comment& cm : app.detail.comments)
    h += commentHeight(app.canvas, cm, textW, cm.expanded);
  return h;
}

int commentsMaxScroll(App& app) {
  return std::max(0, commentsContentHeight(app) - COMMENT_VIEW_H);
}

void loadMoreComments(App& app) {
  if (app.commentLoadingMore || !app.commentHasMore || app.detail.comments.empty()) return;
  const bool pgc = app.detail.pgc;
  const long long oid = pgc ? (app.detail.aid > 0 ? app.detail.aid : app.detail.epId)
                            : app.detail.aid;
  if (oid <= 0) return;
  const int next = app.commentPage + 1;
  const int gen = app.detailGen;
  bili::Auth auth = app.auth;
  app.commentLoadingMore = true;
  app.dirty = true;
  app.tasks.post([&app, gen, auth, oid, pgc, next] {
    std::vector<Comment> cs;
    int total = 0;
    std::string err;
    bool ok = fetchCommentsPage(auth, 1, oid, next, 20, cs, total, err);
    app.tasks.postMain([&app, gen, ok, cs, total, next, err]() mutable {
      if (gen != app.detailGen) return;
      app.commentLoadingMore = false;
      if (ok) {
        for (Comment& c : cs) {
          bool dup = false;
          for (const Comment& old : app.detail.comments)
            if (old.rpid == c.rpid) { dup = true; break; }
          if (!dup) app.detail.comments.push_back(std::move(c));
        }
        app.commentPage = next;
        if (total > 0) app.detail.commentTotal = total;
        app.commentHasMore = (total > 0 && (int)app.detail.comments.size() < total) ||
                             (int)cs.size() >= 20;
        if (app.bodyScroll > commentsMaxScroll(app)) app.bodyScroll = commentsMaxScroll(app);
        app.notify("已加载更多评论");
      } else {
        app.notify(err.empty() ? "评论加载失败" : err);
        app.commentHasMore = false;
      }
      app.dirty = true;
    });
  });
}

void ensureComments(App& app) {
  if (app.tabCommentsLoaded || app.tabCommentsLoading) return;
  const bool pgc = app.detail.pgc;
  const long long oid = pgc ? (app.detail.aid > 0 ? app.detail.aid : app.detail.epId)
                            : app.detail.aid;
  if (oid <= 0) return;
  app.tabCommentsLoading = true;
  const int gen = app.detailGen;
  bili::Auth auth = app.auth;
  app.tasks.post([&app, gen, auth, oid, pgc] {
    std::vector<Comment> cs;
    int total = 0;
    std::string err;
    bool ok = fetchCommentsFor(auth, 1, oid, cs, total, err);
    app.tasks.postMain([&app, gen, ok, cs, total, err]() mutable {
      if (gen != app.detailGen) return;
      app.tabCommentsLoading = false;
      app.detail.commentErr = err;
      if (ok) {
        app.detail.comments = cs;
        app.detail.commentTotal = total;
        app.tabCommentsLoaded = true;
        app.commentPage = 1;
        app.commentHasMore = total > 0 ? ((int)app.detail.comments.size() < total) : true;
        app.commentLoadingMore = false;
        app.commentCursor = 0;
        app.bodyScroll = 0;
      }
      app.dirty = true;
    });
  });
  app.dirty = true;
}

void ensureRelated(App& app) {
  if (app.tabRelatedLoaded || app.tabRelatedLoading) return;
  if (app.detail.pgc) {
    app.detail.related.clear();
    app.tabRelatedLoaded = true;
    return;
  }
  if (app.cur.bvid.empty()) return;
  app.tabRelatedLoading = true;
  const int gen = app.detailGen;
  bili::Auth auth = app.auth;
  std::string bvid = app.cur.bvid;
  app.tasks.post([&app, gen, auth, bvid] {
    std::vector<Card> rel;
    std::string err;
    bool ok = fetchRelated(auth, bvid, rel, err);
    app.tasks.postMain([&app, gen, ok, rel, err]() mutable {
      if (gen != app.detailGen) return;
      app.tabRelatedLoading = false;
      if (ok) {
        app.detail.related = rel;
        app.tabRelatedLoaded = true;
        // 相关推荐只预热当前窗口前 5 条；播放中内存吃紧时交给按需加载
        if (!memoryLow(app)) {
          for (int i = 0; i < static_cast<int>(rel.size()) && i < 5; ++i)
            ensureCoverDownload(app, rel[i]);
        }
      }
      app.dirty = true;
    });
  });
  app.dirty = true;
}

// 按注意力加载：只拉当前 tab，内存允许时顺带预取相邻 tab。
void ensureTabData(App& app, int tab) {
  if (app.detail.loading) return;
  if (app.detail.aid <= 0 && !app.detail.pgc) return;
  if (tab == RT_COMMENTS) ensureComments(app);
  else if (tab == RT_RELATED) ensureRelated(app);
  if (!memoryLow(app)) {
    int next = (tab + 1) % 4;
    if (next == RT_COMMENTS) ensureComments(app);
    else if (next == RT_RELATED) ensureRelated(app);
  }
}

void clampListScroll(App& app, int count, int itemH, int viewH);

void applyRightTab(App& app, int tab) {
  if (tab < 0) tab = 3;
  tab %= 4;
  if (tab == app.rightTab) return;
  app.rightTab = tab;
  app.rightCursor = tab == RT_PARTS ? app.detail.pageIndex : 0;
  app.rightScroll = 0;
  app.bodyScroll = 0;
  app.commentCursor = 0;
  if (tab == RT_RELATED) clampListScroll(app, (int)app.detail.related.size(), 82, 602);
  if (tab == RT_PARTS) clampListScroll(app, (int)app.detail.parts.size(), 62, 602);
  ensureTabData(app, tab);
  app.dirty = true;
}

void clampListScroll(App& app, int count, int itemH, int viewH) {
  int total = count * itemH;
  int maxScroll = std::max(0, total - viewH);
  app.rightScroll = std::clamp(app.rightScroll, 0, maxScroll);
  if (count <= 0) return;
  int top = app.rightCursor * itemH;
  if (top < app.rightScroll) app.rightScroll = top;
  if (top + itemH > app.rightScroll + viewH)
    app.rightScroll = std::min(maxScroll, top + itemH - viewH);
}

void moveRightCursor(App& app, int delta) {
  if (app.rightTab == RT_RELATED) {
    int n = static_cast<int>(app.detail.related.size());
    if (n <= 0) return;
    app.rightCursor = std::clamp(app.rightCursor + delta, 0, n - 1);
    clampListScroll(app, n, 82, 602);
  } else if (app.rightTab == RT_PARTS) {
    int n = static_cast<int>(app.detail.parts.size());
    if (n <= 0) return;
    app.rightCursor = std::clamp(app.rightCursor + delta, 0, n - 1);
    clampListScroll(app, n, 62, 602);
  }
  app.dirty = true;
}

void switchPart(App& app, int idx) {
  if (idx < 0 || idx >= static_cast<int>(app.detail.parts.size())) return;
  if (idx == app.detail.pageIndex) return;
  reportHistoryNow(app, true);
  const PartInfo& p = app.detail.parts[idx];
  app.detail.pageIndex = idx;
  app.cur.cid = p.cid;
  if (!p.bvid.empty()) app.cur.bvid = p.bvid;
  app.detail.epId = p.epId;
  app.detail.duration = p.duration;
  app.cur.durationSec = p.duration;
  app.dur = p.duration > 0 ? p.duration : app.dur;
  app.pos = 0;
  stopPlayback(app);
  if (app.detail.pgc) {
    ++app.detailGen;  // 丢弃上一话的评论请求
    app.tabCommentsLoaded = false;
    app.tabCommentsLoading = false;
    app.detail.comments.clear();
    app.detail.commentTotal = 0;
    app.detail.commentErr.clear();
    app.commentCursor = 0;
    app.bodyScroll = 0;
    app.commentPage = 1;
    app.commentHasMore = false;
    app.commentLoadingMore = false;
  }
  ensureDanmaku(app, app.cur.cid);
  loadPlay(app);
  if (app.detail.pgc && app.rightTab == RT_COMMENTS) ensureComments(app);
  app.notify(app.detail.pgc ? ("切换到 " + p.title) : ("切换到 P" + std::to_string(idx + 1)));
  app.dirty = true;
}

// ---------------------------------------------------------------- 播放页输入
static Page playerBackPage(const App& app) {
  Page p = app.playerReturn;
  if (p == Page::Dynamic || p == Page::History || p == Page::Favorites ||
      p == Page::Search) return p;
  return Page::Home;
}

bool handlePlayer(App& app, InputState& in) {
  if (tap(in, Btn::B)) {
    Page back = playerBackPage(app);
    fq::logInfo("player B -> %d", (int)back);
    go(app, back);
    return true;
  }
  if (tap(in, Btn::X)) {
    setDanmaku(app, !app.danmaku);
    return true;
  }
  // 播放/暂停与光标无关：播放页任何时候按 A 都只切换播放/暂停。
  // 设置区不再响应 A；清晰度/倍速/弹幕/音量都用左右键调整。
  if (tap(in, Btn::A)) {
    togglePlayback(app);
    return true;
  }
  if (tap(in, Btn::L1)) applyRightTab(app, (app.rightTab + 3) % 4);
  if (tap(in, Btn::R1)) applyRightTab(app, (app.rightTab + 1) % 4);
  if (tap(in, Btn::L2)) { if (pageSubReplies(app, -1)) return true; }
  if (tap(in, Btn::R2)) { if (pageSubReplies(app, 1)) return true; }

  // 简介页：左摇杆左右切换操作焦点（关注/点赞/收藏；投币已因风控禁用）
  if (app.rightTab == RT_ABOUT && !app.detail.pgc) {
    float ax = in.axisX;
    if (std::abs(ax) > 0.30f && app.now - app.lastStickAt > 0.18) {
      app.lastStickAt = app.now;
      for (int n = 0; n < 4; ++n) {
        app.aboutAction = (app.aboutAction + (ax > 0 ? 1 : 3)) % 4;
        if (!(app.aboutAction == 2 && app.coinDisabled)) break;
      }
      app.dirty = true;
    }
  }

  // 右栏：左摇杆滚动/选中（不占用 D-PAD）
  float ay = in.axisY;
  if (std::abs(ay) > 0.30f && app.now - app.lastStickAt > 0.13) {
    app.lastStickAt = app.now;
    static double lastStickLog = 0;
    if (app.now - lastStickLog > 1.0) {
      lastStickLog = app.now;
      fq::logInfo("stick axisY=%.2f tab=%d", ay, app.rightTab);
    }
    int dir = ay > 0 ? 1 : -1;
    if (app.rightTab == RT_RELATED || app.rightTab == RT_PARTS) {
      moveRightCursor(app, dir);
    } else if (app.rightTab == RT_ABOUT) {
      app.aboutScroll = std::max(0, app.aboutScroll + dir * 64);
      app.dirty = true;
    } else {
      int n = static_cast<int>(app.detail.comments.size());
      if (n > 0) {
        app.commentCursor = clampInt(app.commentCursor + dir, 0, n - 1);
        ensureCommentVisible(app);
      }
      app.dirty = true;
    }
  }

  // 推荐视频 / 分P：左摇杆选中后按 SELECT 跳转
  if (tap(in, Btn::Select)) {
    if (app.rightTab == RT_ABOUT) {
      if (!app.detail.pgc) activateAboutAction(app);
      return true;
    }
    if (app.rightTab == RT_COMMENTS) {
      toggleCommentReplies(app, app.commentCursor);
      return true;
    }
  }

  const int qualOrder[] = {5, 4, 0, 1, 2, 3};
  static const double rates[] = {0.75, 1.0, 1.25, 1.5, 2.0};

  if (app.zone == Zone::PlayerTransport) {
    int n = 5;
    if (hit(in, Btn::Left)) app.playerFocus = (app.playerFocus + n - 1) % n;
    else if (hit(in, Btn::Right)) app.playerFocus = (app.playerFocus + 1) % n;
    else if (hit(in, Btn::Down)) {
      app.zone = Zone::PlayerSettings;
      app.playerSettingRow = 0;
    }
  } else if (app.zone == Zone::PlayerSettings) {
    if (hit(in, Btn::Up)) {
      if (app.playerSettingRow > 0) --app.playerSettingRow;
      else {
        app.zone = Zone::PlayerTransport;
        app.playerFocus = 2;
      }
      app.dirty = true;
    } else if (hit(in, Btn::Down)) {
      if (app.playerSettingRow < 4) ++app.playerSettingRow;
      app.dirty = true;
    } else if (hit(in, Btn::Left) || hit(in, Btn::Right)) {
      int dir = hit(in, Btn::Left) ? -1 : 1;
      if (app.playerSettingRow == 0) {
        const std::vector<int> vis = visibleQualities(app);
        int qi = 0;
        for (int i = 0; i < static_cast<int>(vis.size()); ++i) if (vis[i] == app.quality) qi = i;
        qi = (qi + dir + static_cast<int>(vis.size())) % static_cast<int>(vis.size());
        applyQuality(app, vis[qi]);
      } else if (app.playerSettingRow == 1) {
        int ri = 1;
        for (int i = 0; i < 5; ++i) if (std::abs(app.playRate - rates[i]) < 0.01) ri = i;
        ri = std::clamp(ri + dir, 0, 4);
        if (std::abs(app.playRate - rates[ri]) > 0.001) applyRate(app, rates[ri]);
      } else if (app.playerSettingRow == 2) {
        setDanmaku(app, !app.danmaku);
      } else if (app.playerSettingRow == 4) {
        static const int areas[] = {10, 25, 50, 75, 100};
        int ai = 4;
        for (int i = 0; i < 5; ++i) if (areas[i] == app.danmakuArea) ai = i;
        ai = std::clamp(ai + dir, 0, 4);
        setDanmakuArea(app, areas[ai]);
      } else {
        int target = std::clamp(app.volume + dir * 5, 0, 100);
        int got = setSystemVolume(target);
        app.volume = got >= 0 ? got : target;
        saveVolumePref(app.paths.data + "/volume.ini", app.volume);
        if (got < 0 && app.vid.active()) app.vid.setVolume(app.volume);
        app.notify("音量 " + std::to_string(app.volume) + "%");
      }
      app.dirty = true;
    }
  }
  app.dirty = true;
  return true;
}

// 两次确认退出，避免误触
bool requestQuit(App& app) {
  if (app.now < app.quitArmedUntil) {
    reportHistoryNow(app, true);
    app.quit = true;
  } else {
    app.quitArmedUntil = app.now + 2.0;
    app.notify("再按一次退出");
  }
  return true;
}

void ensureDynVisible(App& app) {
  int y = 10;
  for (int i = 0; i < app.dynFocus && i < (int)app.dyns.size(); ++i)
    y += dynCardHeight(app, app.dyns[i]) + 10;
  int h = app.dyns.empty() ? 0 : dynCardHeight(app, app.dyns[app.dynFocus]);
  int viewH = BOTTOM - (PANEL + APPBAR_H + 18) - 20;
  if (y < app.dynScroll) app.dynScroll = y;
  if (y + h > app.dynScroll + viewH) app.dynScroll = y + h - viewH;
  app.dynScroll = std::max(0, app.dynScroll);
  if (app.dynFocus >= (int)app.dyns.size() - 3) loadMoreDynamics(app);
}

int dynCommentTextW() {
  const int leftX = CONTENT_X, leftW = 430;
  const int rightW = W - (leftX + leftW + 14) - 16;
  return rightW - 94;
}

int dynCommentViewH() {
  const int top = PANEL + APPBAR_H + 18;
  return (BOTTOM - top - 60) - 8;
}

void ensureDynCommentVisible(App& app) {
  if (app.dynComments.empty()) return;
  app.dynCommentCursor = clampInt(app.dynCommentCursor, 0,
                                  (int)app.dynComments.size() - 1);
  int textW = dynCommentTextW();
  int y = 8;
  for (int i = 0; i < app.dynCommentCursor; ++i) {
    const Comment& cm = app.dynComments[i];
    y += commentHeight(app.canvas, cm, textW, cm.expanded);
  }
  const Comment& sel = app.dynComments[app.dynCommentCursor];
  int h = commentHeight(app.canvas, sel, textW, sel.expanded);
  int viewH = dynCommentViewH();
  if (sel.expanded || h > viewH) {
    app.dynCommentScroll = std::max(0, y - 4);
  } else {
    if (y < app.dynCommentScroll) app.dynCommentScroll = y;
    if (y + h > app.dynCommentScroll + viewH)
      app.dynCommentScroll = y + h - viewH;
  }
  app.dynCommentScroll = std::max(0, app.dynCommentScroll);
}

void fetchDynSubPage(App& app, int idx, int pn) {
  if (idx < 0 || idx >= (int)app.dynComments.size()) return;
  Comment& cm = app.dynComments[idx];
  if (cm.subLoading) return;
  cm.subLoading = true;
  int gen = app.dynCommentGen;
  int type = app.commentCtxType;
  long long oid = app.commentCtxOid;
  long long root = cm.rpid;
  bili::Auth auth = app.auth;
  app.tasks.post([&app, gen, type, oid, root, auth, pn] {
    std::vector<Comment> subs;
    std::string err;
    bool ok = fetchSubRepliesFor(auth, type, oid, root, subs, err, pn, 20);
    app.tasks.postMain([&app, gen, root, ok, subs = std::move(subs)]() mutable {
      if (gen != app.dynCommentGen) return;
      for (Comment& c : app.dynComments) {
        if (c.rpid != root) continue;
        c.subLoading = false;
        if (ok) {
          for (Comment& sub : subs) {
            bool dup = false;
            for (const Comment& old : c.children)
              if (old.rpid == sub.rpid) { dup = true; break; }
            if (!dup) c.children.push_back(std::move(sub));
          }
          c.subLoaded = (int)c.children.size() >= c.replies;
        }
        break;
      }
      app.dirty = true;
    });
  });
}

void toggleDynCommentReplies(App& app, int idx) {
  if (idx < 0 || idx >= (int)app.dynComments.size()) return;
  Comment& cm = app.dynComments[idx];
  if (!cm.expanded) {
    cm.expanded = true;
    cm.subPage = 0;
    if (!cm.subLoaded) fetchDynSubPage(app, idx, 1);
    ensureDynCommentVisible(app);
  } else {
    cm.expanded = false;
    ensureDynCommentVisible(app);
  }
  app.dirty = true;
}

bool pageDynSubReplies(App& app, int dir) {
  int idx = app.dynCommentCursor;
  if (idx < 0 || idx >= (int)app.dynComments.size()) return false;
  Comment& cm = app.dynComments[idx];
  if (!cm.expanded) return false;
  int total = subPageTotal(cm);
  int np = cm.subPage + dir;
  if (np < 0 || np >= total) return false;
  cm.subPage = np;
  ensureDynCommentVisible(app);
  int start = np * kSubPageSize;
  if (start >= (int)cm.children.size() && (int)cm.children.size() < cm.replies)
    fetchDynSubPage(app, idx, (int)cm.children.size() / 20 + 1);
  app.dirty = true;
  return true;
}

bool handleDynamic(App& app, InputState& in) {
  if (app.dynShowImage) {
    if (tap(in, Btn::B) || tap(in, Btn::A)) {
      app.dynShowImage = false;
      app.dirty = true;
      return true;
    }
    if (!app.dyns.empty()) {
      int n = (int)app.dyns[app.dynFocus].images.size();
      if (n > 0 && (hit(in, Btn::Left) || hit(in, Btn::Up))) {
        app.dynImage = (app.dynImage + n - 1) % n;
        app.dirty = true;
      }
      if (n > 0 && (hit(in, Btn::Right) || hit(in, Btn::Down))) {
        app.dynImage = (app.dynImage + 1) % n;
        app.dirty = true;
      }
    }
    return true;
  }
  if (tap(in, Btn::B)) { go(app, Page::Home); return true; }
  if (!app.dyns.empty()) {
    if (hit(in, Btn::Up) && app.dynFocus > 0) {
      selectDynamic(app, app.dynFocus - 1, false);
      ensureDynVisible(app);
      app.dirty = true;
      return true;
    }
    if (hit(in, Btn::Down) && app.dynFocus + 1 < (int)app.dyns.size()) {
      selectDynamic(app, app.dynFocus + 1, false);
      ensureDynVisible(app);
      app.dirty = true;
      return true;
    }
    Dynamic& d = app.dyns[app.dynFocus];
    int n = dynMediaCount(d);
    if (n > 0) {
      app.dynImage = clampInt(app.dynImage, 0, n - 1);
      if (hit(in, Btn::Left)) { app.dynImage = (app.dynImage + n - 1) % n; app.dirty = true; return true; }
      if (hit(in, Btn::Right)) { app.dynImage = (app.dynImage + 1) % n; app.dirty = true; return true; }
    }
    if (tap(in, Btn::A)) {
      int imgCount = std::min<int>(3, (int)d.images.size());
      int vidIdx = imgCount;
      bool onForwardVideo = dynHasForwardVideo(d) && app.dynImage == vidIdx;
      // 普通视频动态的 images 里含封面，A 必须直接播；只有图片动态才开大图。
      const Dynamic* play = nullptr;
      if (dynHasForwardVideo(d)) {
        if (onForwardVideo) play = d.orig.get();
        else if (app.dynImage < imgCount) app.dynShowImage = true;
      } else if (!d.bvid.empty()) {
        play = &d;
      } else if (app.dynImage < imgCount) {
        app.dynShowImage = true;
      }
      if (play) {
        Card c;
        c.bvid = play->bvid; c.title = play->title; c.cover = play->cover;
        c.up = play->user.empty() ? d.user : play->user;
        openPlayer(app, c);
      }
      app.dirty = true;
      return true;
    }
  }

  // 右栏评论：摇杆移动选中，SELECT 展开/收起楼中楼
  if (!app.dynComments.empty()) {
    int dir = 0;
    if (std::fabs(in.axisY) > 0.35f) {
      if (app.now - app.lastStickAt > 0.16) {
        app.lastStickAt = app.now;
        dir = in.axisY > 0 ? 1 : -1;
      }
    }
    if (dir) {
      app.dynCommentCursor = clampInt(app.dynCommentCursor + dir, 0,
                                      (int)app.dynComments.size() - 1);
      ensureDynCommentVisible(app);
      app.dirty = true;
    }
    if (tap(in, Btn::L2)) { pageDynSubReplies(app, -1); return true; }
    if (tap(in, Btn::R2)) { pageDynSubReplies(app, 1); return true; }
    if (tap(in, Btn::Select)) {
      toggleDynCommentReplies(app, app.dynCommentCursor);
      return true;
    }
  }
  return true;
}

// ---------------------------------------------------------------- 浏览页输入
// 首页/历史/收藏：左摇杆按网格移动焦点；一次推杆走一格，按住连续移动。
bool browseStick(App& app, InputState& in) {
  float ax = in.axisX, ay = in.axisY;
  const float DZ = 0.22f;  // 这颗杆轻推时轴值偏小；0.48/0.28 都会漏
  int dx = 0, dy = 0;
  if (std::fabs(ax) > DZ || std::fabs(ay) > DZ) {
    // 斜推时只取主方向，避免一次操作同时横竖跳两格
    if (std::fabs(ax) > std::fabs(ay)) dx = ax > 0 ? 1 : -1;
    else dy = ay > 0 ? 1 : -1;
  }
  if (!dx && !dy) {
    // 回中后清零，下一次轻推立即响应；否则快速连推会被节流吞掉
    app.lastBrowseStickAt = -1.0e9;
    return false;
  }
  if (app.lastBrowseStickAt > 0 && app.now - app.lastBrowseStickAt < 0.12) return false;
  app.lastBrowseStickAt = app.now;

  // 左栏也用摇杆上下走，右推进入内容
  if (app.zone == Zone::Rail) {
    if (dy) app.rail = (app.rail + (dy > 0 ? 1 : 5)) % 6;
    if (dx > 0) {
      if (app.page == Page::Home || app.page == Page::History || app.page == Page::Favorites)
        app.zone = Zone::Grid;
      else if (app.page == Page::Profile) app.zone = Zone::ProfileRows;
      else if (app.page == Page::Settings) app.zone = Zone::SettingsRows;
      else if (app.page == Page::Search) app.zone = Zone::SearchBox;
    }
    app.dirty = true;
    return true;
  }
  if (app.zone != Zone::Grid) return false;
  if (app.page != Page::Home && app.page != Page::History && app.page != Page::Favorites)
    return false;

  int n = cardCount(app);
  if (n <= 0) return false;
  int* fp = &app.gridFocus;
  int* sp = &app.gridScroll;
  if (app.page == Page::History) { fp = &app.histFocus; sp = &app.histScroll; }
  else if (app.page == Page::Favorites) { fp = &app.favFocus; sp = &app.favScroll; }
  int cur = clampInt(*fp, 0, n - 1);
  int row = cur / COLS, col = cur % COLS;
  if (dx) col = clampInt(col + dx, 0, COLS - 1);
  if (dy) {
    int rows = (n + COLS - 1) / COLS;
    row = clampInt(row + dy, 0, rows - 1);
  }
  *fp = std::min(row * COLS + col, n - 1);
  if (app.page == Page::Home && *fp >= static_cast<int>(app.homeCards[app.homeTab].size()) - 6)
    loadMoreHome(app);
  if (app.page == Page::History && *fp >= n - 6) loadMoreHistory(app);
  if (app.page == Page::Favorites && *fp >= n - 6) loadMoreFavorites(app);
  ensureGridVisible(app, *fp, *sp, HOME_TOP);
  app.dirty = true;
  return true;
}

bool handleBrowse(App& app, InputState& in) {
  if (browseStick(app, in)) return true;
  if (tap(in, Btn::Y)) {
    if (app.page == Page::Profile) {
      if (!app.auth.logged()) startLogin(app);
      else app.notify("已登录");
      return true;
    }
    go(app, Page::Search);
    app.zone = Zone::SearchBox;
    return true;
  }
  if (tap(in, Btn::Start)) {
    go(app, Page::Settings);
    return true;
  }
  if (tap(in, Btn::B)) {
    // Settings is a full page, not a sub-focus of Home: B leaves it directly.
    if (app.page == Page::Settings) {
      go(app, Page::Home);
      return true;
    }
    if (app.zone != Zone::Rail) {
      app.zone = Zone::Rail;
      app.dirty = true;
      return true;
    }
    if (app.page != Page::Home) {
      go(app, Page::Home);
      return true;
    }
    requestQuit(app);
    return true;
  }
  if (tap(in, Btn::X)) {
    if (app.page == Page::Home) loadHome(app, app.homeTab, true);
    else if (app.page == Page::Search && !app.query.empty()) loadSearch(app);
    app.notify("已刷新");
    return true;
  }
  if (tap(in, Btn::L1) || tap(in, Btn::R1)) {
    if (app.page == Page::Home) {
      int n = static_cast<int>(homeTabs().size());
      app.homeTab = (app.homeTab + (tap(in, Btn::R1) ? 1 : n - 1)) % n;
      app.gridFocus = 0;
      app.gridScroll = 0;
      app.zone = Zone::Grid;  // 切完 tab 直接聚焦视频，Left/Right 不再切 tab
      loadHome(app, app.homeTab);
      app.dirty = true;
      return true;
    }
  }
  if (app.zone == Zone::Rail) {
    if (hit(in, Btn::Up)) app.rail = (app.rail + 5) % 6;
    else if (hit(in, Btn::Down)) app.rail = (app.rail + 1) % 6;
    else if (tap(in, Btn::A)) openRail(app);
    else if (hit(in, Btn::Right)) {
      if (app.page == Page::Home) app.zone = Zone::Grid;
      else if (app.page == Page::Search) app.zone = Zone::SearchBox;
      else if (app.page == Page::History || app.page == Page::Favorites) app.zone = Zone::Grid;
      else if (app.page == Page::Dynamic) app.zone = Zone::DynamicFeed;
      else if (app.page == Page::Settings) app.zone = Zone::SettingsRows;
    } else {
      return false;
    }
    app.dirty = true;
    return true;
  }

  switch (app.page) {
    case Page::Home: {
      if (app.zone == Zone::HomeTabs) {
        // L1/R1 已经负责切 tab；Left/Right/Down 直接进入视频网格
        if (hit(in, Btn::Left) || hit(in, Btn::Right) || hit(in, Btn::Down)) {
          app.zone = Zone::Grid;
          app.gridFocus = 0;
          app.gridScroll = 0;
        } else if (hit(in, Btn::Up)) {
          app.zone = Zone::Rail;
        } else {
          return false;
        }
      } else {  // Grid
        int n = cardCount(app);
        if (!n) return false;
        if (hit(in, Btn::Left)) app.gridFocus = (app.gridFocus + n - 1) % n;
        else if (hit(in, Btn::Right)) app.gridFocus = (app.gridFocus + 1) % n;
        else if (hit(in, Btn::Up)) {
          if (app.gridFocus < COLS) app.zone = Zone::Rail;
          else app.gridFocus -= COLS;
        } else if (hit(in, Btn::Down)) {
          if (app.gridFocus + COLS < n) app.gridFocus += COLS;
        } else if (tap(in, Btn::A)) {
          const auto& list = app.homeCards[app.homeTab];
          openPlayer(app, list[app.gridFocus]);
          return true;
        } else return false;
        if (app.gridFocus >= static_cast<int>(app.homeCards[app.homeTab].size()) - 6)
          loadMoreHome(app);
        ensureGridVisible(app, app.gridFocus, app.gridScroll, HOME_TOP);
      }
      break;
    }
    case Page::History:
    case Page::Favorites: {
      int& focus = app.page == Page::History ? app.histFocus : app.favFocus;
      int& scroll = app.page == Page::History ? app.histScroll : app.favScroll;
      int n = cardCount(app);
      if (!n) return false;
      if (hit(in, Btn::Left)) focus = (focus + n - 1) % n;
      else if (hit(in, Btn::Right)) focus = (focus + 1) % n;
      else if (hit(in, Btn::Up)) {
        if (focus < COLS) app.zone = Zone::Rail;
        else focus -= COLS;
      } else if (hit(in, Btn::Down)) {
        if (focus + COLS < n) focus += COLS;
      } else if (tap(in, Btn::A)) {
        const auto& list = app.page == Page::History ? app.historyCards : app.favCards;
        openPlayer(app, list[focus]);
        return true;
      } else return false;
      if (focus >= n - 6) {
        if (app.page == Page::History) loadMoreHistory(app);
        else loadMoreFavorites(app);
      }
      ensureGridVisible(app, focus, scroll, HOME_TOP);
      break;
    }
    case Page::Search: {
      if (app.searchDone && !app.showKeyboard && (tap(in, Btn::L1) || tap(in, Btn::R1))) {
        switchSearchTab(app, tap(in, Btn::L1) ? -1 : 1);
        return true;
      }
      if (app.zone == Zone::SearchBox) {
        if (tap(in, Btn::A)) {
          app.showKeyboard = true;
          app.keyBuf = app.query;
          app.pinyinBuf.clear();
          app.cands.clear();
          app.candSel = 0;
          app.pinyinBuf.clear();
          app.cands.clear();
          app.keyFocus = 0;
          app.dirty = true;
        } else if (tap(in, Btn::B)) {
          if (!app.query.empty()) {
            auto cps = utf8Decode(app.query);
            if (!cps.empty()) cps.pop_back();
            app.query.clear();
            for (auto cp : cps) app.query += utf8Encode(cp);
          } else {
            go(app, Page::Home);
          }
          app.dirty = true;
          return true;
        } else if (hit(in, Btn::Down)) {
          if (app.searchDone) { app.zone = Zone::SearchResults; app.searchResultFocus = 0; }
          else app.zone = Zone::SearchChips;
        } else if (hit(in, Btn::Up)) app.zone = Zone::Rail;
        else return false;
      } else if (app.zone == Zone::SearchChips) {
        int n = static_cast<int>(hotWords().size());
        if (hit(in, Btn::Left)) app.searchChip = (app.searchChip + n - 1) % n;
        else if (hit(in, Btn::Right)) app.searchChip = (app.searchChip + 1) % n;
        else if (hit(in, Btn::Up)) app.zone = Zone::SearchBox;
        else if (hit(in, Btn::Down)) {
          if (app.searchDone) {
            app.zone = Zone::SearchResults;
            app.searchResultFocus = 0;
          }
        } else if (tap(in, Btn::A)) {
          app.query = hotWords()[app.searchChip];
          runSearch(app);
        } else return false;
      } else {  // results
        auto& list = searchCardsRef(app);
        int n = static_cast<int>(list.size());
        if (!n) {
          if (tap(in, Btn::A) && searchActiveError(app)) {
            if (app.searchTab == 0) fetchSearchPage(app, app.query, 1, false);
            else fetchSearchOther(app, app.searchTab, 1, false);
            app.notify("重新搜索…");
            return true;
          }
          return false;
        }
        if (hit(in, Btn::Left)) app.searchResultFocus = (app.searchResultFocus + n - 1) % n;
        else if (hit(in, Btn::Right)) app.searchResultFocus = (app.searchResultFocus + 1) % n;
        else if (hit(in, Btn::Up)) {
          if (app.searchResultFocus < COLS) app.zone = Zone::SearchBox;
          else app.searchResultFocus -= COLS;
        } else if (hit(in, Btn::Down)) {
          if (app.searchResultFocus + COLS < n) app.searchResultFocus += COLS;
        } else if (tap(in, Btn::A)) {
          const Card& card = list[app.searchResultFocus];
          if (card.pgc || card.live || !card.bvid.empty()) { openPlayer(app, card); return true; }
          app.notify("UP 主主页暂未接入");
          return true;
        } else return false;
        ensureGridVisible(app, app.searchResultFocus, app.searchResultScroll,
                          PANEL + APPBAR_H + 178);
      }
      break;
    }
    case Page::Profile: {
      const bool canLogin = !app.auth.logged();
      if (hit(in, Btn::Up)) {
        if (app.profileRow == 0) {
          if (canLogin) app.profileRow = -1;
          else app.zone = Zone::Rail;
        } else if (app.profileRow == -1) {
          app.zone = Zone::Rail;
        } else {
          --app.profileRow;
        }
      } else if (hit(in, Btn::Down)) {
        if (app.profileRow < 0) app.profileRow = 0;
        else if (app.profileRow < 2) ++app.profileRow;
      } else if (tap(in, Btn::A)) {
        if (app.profileRow == -1) {
          startLogin(app);
        } else {
          switch (app.profileRow) {
            case 0: go(app, Page::History); break;
            case 1: go(app, Page::Favorites); break;
            case 2: go(app, Page::Settings); break;
            default: break;
          }
        }
        return true;
      } else if (tap(in, Btn::Y) && canLogin) {
        startLogin(app);
        return true;
      } else return false;
      break;
    }
    case Page::Settings: {
      if (app.zone == Zone::SettingsProfile) {
        if (hit(in, Btn::Up)) app.zone = Zone::Rail;
        else if (hit(in, Btn::Down)) { app.zone = Zone::SettingsRows; app.settingsRow = 0; }
        else if (tap(in, Btn::A) && !app.auth.logged()) startLogin(app);
        else return false;
        app.dirty = true;
        return true;
      }
      if (hit(in, Btn::Up)) {
        if (app.settingsRow == 0) app.zone = Zone::SettingsProfile;
        else --app.settingsRow;
      } else if (hit(in, Btn::Down)) {
        if (app.settingsRow < 9) ++app.settingsRow;
      } else if (tap(in, Btn::A)) {
        if (app.settingsRow == 1) {
          app.defaultQuality = (app.defaultQuality + 1) % 6;
          app.quality = app.defaultQuality;
          app.qualityFocus = 0;
          saveQualityPref(app.paths.data + "/quality.ini", app.defaultQuality);
          static const char* qn[] = {"1080P60（硬解）", "1080P", "720P60（硬解）", "480P", "4K（HEVC 优先）", "自动（4K 高码率降 1080P60）"};
          app.notify(std::string("默认清晰度：") + qn[app.defaultQuality]);
        } else if (app.settingsRow == 2) {
          app.liveQn = app.liveQn == 250 ? 400 : app.liveQn == 400 ? 10000 : 250;
          saveLiveQnPref(app.paths.data + "/live.ini", app.liveQn);
          app.notify(std::string("直播默认清晰度：") + (app.liveQn == 250 ? "超清 720P" : app.liveQn == 400 ? "蓝光 1080P" : "原画 1080P+"));
        } else if (app.settingsRow == 3) {
          app.showStats = !app.showStats;
          saveStatsPref(app.paths.data + "/stats.ini", app.showStats);
          if (!app.showStats) app.vid.clearOsd();
          app.notify(app.showStats ? "性能角标已开启" : "性能角标已关闭");
        } else if (app.settingsRow == 4) {
          app.danmaku = !app.danmaku;
          app.notify(app.danmaku ? "弹幕已开启" : "弹幕已关闭");
        } else if (app.settingsRow == 6) {
          static const int areas[] = {10, 25, 50, 75, 100};
          int ai = 4;
          for (int i = 0; i < 5; ++i) if (areas[i] == app.danmakuArea) ai = i;
          setDanmakuArea(app, areas[(ai + 1) % 5]);
        } else if (app.settingsRow == 8) {
          clearCaches(app.paths);
          app.notify("封面/弹幕缓存已清理");
        } else if (app.settingsRow == 9) {
          openAbout(app);
        } else {
          app.notify("设置项：壳阶段仅展示，接配置模块后生效");
        }
        return true;
      } else return false;
      break;
    }
    default: break;
  }
  app.dirty = true;
  return true;
}

// ---------------------------------------------------------------- 触摸

constexpr int SEARCH_GRID_TOP = PANEL + APPBAR_H + 92 + 50 + 36;

struct TouchList {
  const std::vector<Card>* cards = nullptr;
  int* scroll = nullptr;
  int* focus = nullptr;
  Zone zone = Zone::Grid;
  int top = HOME_TOP;
  int kind = 0;
};

bool touchListFor(App& app, int kind, TouchList& out) {
  out = TouchList{};
  out.kind = kind;
  switch (kind) {
    case 1:
      if (app.page != Page::Home) return false;
      out.cards = &app.homeCards[app.homeTab];
      out.scroll = &app.gridScroll;
      out.focus = &app.gridFocus;
      out.zone = Zone::Grid;
      out.top = HOME_TOP;
      return true;
    case 2:
      if (app.page != Page::Search || !app.searchDone) return false;
      out.cards = &searchCardsRef(app);
      out.scroll = &app.searchResultScroll;
      out.focus = &app.searchResultFocus;
      out.zone = Zone::SearchResults;
      out.top = SEARCH_GRID_TOP;
      return true;
    case 3:
      if (app.page != Page::History) return false;
      out.cards = &app.historyCards;
      out.scroll = &app.histScroll;
      out.focus = &app.histFocus;
      out.zone = Zone::Grid;
      out.top = HOME_TOP;
      return true;
    case 4:
      if (app.page != Page::Favorites) return false;
      out.cards = &app.favCards;
      out.scroll = &app.favScroll;
      out.focus = &app.favFocus;
      out.zone = Zone::Grid;
      out.top = HOME_TOP;
      return true;
    default: return false;
  }
}

int touchKindAt(App& app, int x, int y) {
  if (x < RAIL_W || y < 0 || y >= BOTTOM) return 0;
  if (app.page == Page::Home && y >= HOME_TOP) return 1;
  if (app.page == Page::Search && app.searchDone && y >= SEARCH_GRID_TOP) return 2;
  if (app.page == Page::History && y >= HOME_TOP) return 3;
  if (app.page == Page::Favorites && y >= HOME_TOP) return 4;
  return 0;
}

int touchMaxScroll(const TouchList& list) {
  int n = static_cast<int>(list.cards ? list.cards->size() : 0);
  int rows = (n + COLS - 1) / COLS;
  int contentH = rows * (CARD_H + GAP_Y) - GAP_Y;
  return std::max(0, contentH - (BOTTOM - list.top));
}

void touchLoadMore(App& app, int kind) {
  if (kind == 1) loadMoreHome(app);
  else if (kind == 2) loadMoreSearch(app);
  else if (kind == 3) loadMoreHistory(app);
  else if (kind == 4) loadMoreFavorites(app);
}

bool touchOpenAt(App& app, const TouchList& list, int sx, int sy, int startScroll) {
  if (!list.cards) return false;
  int col = (sx - CONTENT_X) / (CARD_W + GAP_X);
  int row = (sy - list.top + startScroll) / (CARD_H + GAP_Y);
  if (col < 0 || col >= COLS || row < 0) return false;
  int idx = row * COLS + col;
  if (idx >= static_cast<int>(list.cards->size())) return false;
  int cx = CONTENT_X + col * (CARD_W + GAP_X);
  int cy = list.top + row * (CARD_H + GAP_Y) - startScroll;
  if (sx < cx || sx >= cx + CARD_W || sy < cy || sy >= cy + CARD_H) return false;
  *list.focus = idx;
  app.zone = list.zone;
  openPlayer(app, (*list.cards)[idx]);
  return true;
}

int dynFeedMaxScroll(App& app) {
  int top = PANEL + APPBAR_H + 18;
  int h = 10;
  for (const auto& d : app.dyns) h += dynCardHeight(app, d) + 10;
  return std::max(0, h - (BOTTOM - top - 10));
}

int dynCommentMaxScroll(App& app) {
  int h = 8;
  int textW = dynCommentTextW();
  for (const auto& cm : app.dynComments)
    h += commentHeight(app.canvas, cm, textW, cm.expanded);
  return std::max(0, h - dynCommentViewH());
}

bool handleDynamicTouch(App& app, InputState& in) {
  int x = in.touchX, y = in.touchY;
  if (app.dynShowImage) {
    app.dynShowImage = false;
    app.dirty = true;
    return true;
  }
  const int top = PANEL + APPBAR_H + 18;
  const int leftX = CONTENT_X, leftW = 430;
  const int rightX = leftX + leftW + 14;
  const int rightW = W - rightX - 16;
  const int cTop = top + 52;
  const int cBottom = BOTTOM - 8;
  if (app.touchDragActive && (app.touchListKind == 5 || app.touchListKind == 6)) {
    int* scroll = app.touchListKind == 5 ? &app.dynScroll : &app.dynCommentScroll;
    int maxScroll = app.touchListKind == 5 ? dynFeedMaxScroll(app) : dynCommentMaxScroll(app);
    if (in.touchReleased) {
      int dy = y - app.touchDragStartY;
      bool moved = app.touchDragMoved || std::abs(dy) > 6;
      app.touchDragActive = false;
      app.touchDragMoved = false;
      if (moved) {
        *scroll = clampInt(app.touchDragStartScroll - static_cast<int>(std::lround(dy * 1.35)),
                           0, maxScroll);
        double dt = std::max(0.016, app.now - app.touchDragLastAt);
        app.touchScrollVel = std::clamp(-static_cast<double>(y - app.touchDragLastY) * 1.35 / dt,
                                        -3000.0, 3000.0);
        app.touchScrollFling = std::abs(app.touchScrollVel) > 120.0;
      } else if (app.touchListKind == 5) {
        int yy = top + 10 - app.dynScroll;
        for (int i = 0; i < (int)app.dyns.size(); ++i) {
          int h = dynCardHeight(app, app.dyns[i]);
          if (y >= yy && y <= yy + h) {
            selectDynamic(app, i, false);
            ensureDynVisible(app);
            break;
          }
          yy += h + 10;
        }
      } else {
        int textW = dynCommentTextW();
        int yy = 8 - app.dynCommentScroll;
        for (int i = 0; i < (int)app.dynComments.size(); ++i) {
          int h = commentHeight(app.canvas, app.dynComments[i], textW,
                                app.dynComments[i].expanded);
          if (y >= top + 52 + yy && y <= top + 52 + yy + h) {
            app.dynCommentCursor = i;
            if (app.dynComments[i].replies > 0) toggleDynCommentReplies(app, i);
            break;
          }
          yy += h;
        }
      }
      app.dirty = true;
      return true;
    }
    if (in.touchDown) {
      int dy = y - app.touchDragStartY;
      double dt = app.now - app.touchDragLastAt;
      if (dt > 0.001) {
        app.touchScrollVel = std::clamp(-static_cast<double>(y - app.touchDragLastY) * 1.35 / dt,
                                        -3000.0, 3000.0);
      }
      app.touchDragLastY = y;
      app.touchDragLastAt = app.now;
      if (std::abs(dy) > 6) app.touchDragMoved = true;
      if (app.touchDragMoved) {
        *scroll = clampInt(app.touchDragStartScroll - static_cast<int>(std::lround(dy * 1.35)),
                           0, maxScroll);
        app.dirty = true;
      }
      return true;
    }
    return true;
  }
  if (!in.touchPressed && !in.touchDown) return false;
  int kind = 0;
  int* scroll = nullptr;
  if (x >= leftX && x <= leftX + leftW && y >= top && y <= cBottom) {
    kind = 5;
    scroll = &app.dynScroll;
  } else if (x >= rightX && x <= rightX + rightW && y >= cTop && y <= cBottom) {
    kind = 6;
    scroll = &app.dynCommentScroll;
  }
  if (!kind) return false;
  int sx = in.touchStartValid ? in.touchStartX : x;
  int sy = in.touchStartValid ? in.touchStartY : y;
  app.touchDragActive = true;
  app.touchDragMoved = false;
  app.touchDragStartX = sx;
  app.touchDragStartY = sy;
  app.touchDragStartScroll = *scroll;
  app.touchDragLastY = sy;
  app.touchDragLastAt = app.now;
  app.touchScrollVel = 0;
  app.touchScrollFling = false;
  app.touchListKind = kind;
  return true;
}

int playerRightMaxScroll(App& app) {
  int n = app.rightTab == RT_PARTS ? (int)app.detail.parts.size()
                                   : (int)app.detail.related.size();
  int itemH = app.rightTab == RT_PARTS ? 62 : 82;
  return std::max(0, n * itemH - 602);
}

bool handlePlayerRightTouch(App& app, InputState& in) {
  if (app.page != Page::Player ||
      (app.rightTab != RT_PARTS && app.rightTab != RT_RELATED)) return false;
  int x = in.touchX, y = in.touchY;
  const int panelX = 476, panelY = PANEL + 24, panelW = 528;
  const int viewY = panelY + 66, viewH = 602;
  if (app.touchDragActive && (app.touchListKind == 7 || app.touchListKind == 8)) {
    int maxScroll = playerRightMaxScroll(app);
    if (in.touchReleased) {
      int dy = y - app.touchDragStartY;
      bool moved = app.touchDragMoved || std::abs(dy) > 6;
      app.touchDragActive = false;
      app.touchDragMoved = false;
      if (moved) {
        app.rightScroll = clampInt(app.touchDragStartScroll - (int)std::lround(dy * 1.35),
                                   0, maxScroll);
        double dt = std::max(0.016, app.now - app.touchDragLastAt);
        app.touchScrollVel = std::clamp(-static_cast<double>(y - app.touchDragLastY) * 1.35 / dt,
                                        -3000.0, 3000.0);
        app.touchScrollFling = std::abs(app.touchScrollVel) > 120.0;
      } else {
        if (app.rightTab == RT_PARTS) {
          int idx = (y - viewY - 6 + app.rightScroll) / 62;
          if (idx >= 0 && idx < (int)app.detail.parts.size()) {
            app.rightCursor = idx;
            switchPart(app, idx);
          }
        } else {
          int idx = (y - viewY - 6 + app.rightScroll) / 82;
          if (idx >= 0 && idx < (int)app.detail.related.size()) {
            app.rightCursor = idx;
            openPlayer(app, app.detail.related[idx]);
          }
        }
      }
      app.dirty = true;
      return true;
    }
    if (in.touchDown) {
      int dy = y - app.touchDragStartY;
      double dt = app.now - app.touchDragLastAt;
      if (dt > 0.001) {
        app.touchScrollVel = std::clamp(-static_cast<double>(y - app.touchDragLastY) * 1.35 / dt,
                                        -3000.0, 3000.0);
      }
      app.touchDragLastY = y;
      app.touchDragLastAt = app.now;
      if (std::abs(dy) > 6) app.touchDragMoved = true;
      if (app.touchDragMoved) {
        app.rightScroll = clampInt(app.touchDragStartScroll - (int)std::lround(dy * 1.35),
                                   0, maxScroll);
        app.dirty = true;
      }
      return true;
    }
    return true;
  }
  if (!in.touchPressed && !in.touchDown) return false;
  if (x < panelX || x > panelX + panelW || y < viewY || y > viewY + viewH) return false;
  // Tapping the tab strip is handled by the normal player touch path.
  app.touchDragActive = true;
  app.touchDragMoved = false;
  app.touchDragStartX = in.touchStartValid ? in.touchStartX : x;
  app.touchDragStartY = in.touchStartValid ? in.touchStartY : y;
  app.touchDragStartScroll = app.rightScroll;
  app.touchDragLastY = app.touchDragStartY;
  app.touchDragLastAt = app.now;
  app.touchScrollVel = 0;
  app.touchScrollFling = false;
  app.touchListKind = app.rightTab == RT_PARTS ? 7 : 8;
  return true;
}

bool handleTouch(App& app, InputState& in) {
  int x = in.touchX, y = in.touchY;
  if (app.showAbout) {
    for (int i = 0; i < 4; ++i) {
      const SDL_Rect& b = app.aboutFollowRects[i];
      if (b.w > 0 && x >= b.x && x <= b.x + b.w && y >= b.y && y <= b.y + b.h) {
        toggleAuthorFollow(app, i);
        return true;
      }
    }
    app.showAbout = false;
    app.dirty = true;
    return true;
  }
  // 点赞按钮长按：三连动画。按住期间不立刻点赞，松手时区分短按/取消。
  if (app.tripleActive) {
    if (in.touchDown || in.touchReleased) app.tripleLastSeen = app.now;
    if (in.touchReleased) {
      bool tapped = (app.now - app.tripleStart) < 0.35 &&
                    std::abs(x - app.tripleX) <= 36 && std::abs(y - app.tripleY) <= 36;
      if (!app.tripleDone && tapped) toggleLike(app);
      app.tripleActive = false;
      app.tripleDone = false;
      app.dirty = true;
      return true;
    }
    if (in.touchDown) {
      if (std::abs(x - app.tripleX) > 36 || std::abs(y - app.tripleY) > 36) {
        app.tripleActive = false;
        app.tripleDone = false;
      } else {
        double p = (app.now - app.tripleStart - 0.20) / 1.0;
        if (p >= 1.0 && !app.tripleDone) {
          app.tripleDone = true;
          completeTriple(app);
        }
      }
      app.dirty = true;
      return true;
    }
    // 松手事件可能被合成/漏帧；超过 0.25s 没有任何触摸状态就取消，避免“点一下就自己转完”。
    if (app.now - app.tripleLastSeen > 0.25) {
      app.tripleActive = false;
      app.tripleDone = false;
    }
    app.dirty = true;
    return true;
  }
  // Dynamic feed/comments own their touch state; dispatch before the fixed
  // grid TouchList so a drag started here is not cleared as "invalid grid".
  if (app.page == Page::Dynamic && handleDynamicTouch(app, in)) return true;
  if (app.page == Page::Player && handlePlayerRightTouch(app, in)) return true;
  // Video grids: finger drag scrolls; a short tap without movement opens the
  // card under the finger. Shared by home, search results, history, favorites.
  if (app.touchDragActive) {
    TouchList list;
    if (!touchListFor(app, app.touchListKind, list)) {
      app.touchDragActive = false;
      app.touchDragMoved = false;
      app.touchScrollFling = false;
      return true;
    }
    int maxScroll = touchMaxScroll(list);
    if (in.touchReleased) {
      int sx = app.touchDragStartX, sy = app.touchDragStartY;
      int dy = y - sy;
      bool moved = app.touchDragMoved || std::abs(dy) > 6;
      app.touchDragActive = false;
      app.touchDragMoved = false;
      if (moved) {
        constexpr double kGain = 1.35;
        *list.scroll = clampInt(app.touchDragStartScroll -
                                    static_cast<int>(std::lround(dy * kGain)),
                                0, maxScroll);
        double dt = std::max(0.016, app.now - app.touchDragLastAt);
        double v = -static_cast<double>(y - app.touchDragLastY) * kGain / dt;
        app.touchScrollVel = std::clamp(v, -4000.0, 4000.0);
        app.touchScrollFling = std::abs(app.touchScrollVel) > 120.0;
        if (*list.scroll > maxScroll - 140) touchLoadMore(app, list.kind);
      } else {
        touchOpenAt(app, list, sx, sy, app.touchDragStartScroll);
      }
      app.dirty = true;
      return true;
    }
    if (in.touchDown) {
      int dy = y - app.touchDragStartY;
      constexpr double kGain = 1.35;
      double dt = app.now - app.touchDragLastAt;
      if (dt > 0.001) {
        double v = -static_cast<double>(y - app.touchDragLastY) * kGain / dt;
        app.touchScrollVel = std::clamp(v, -4000.0, 4000.0);
      }
      app.touchDragLastY = y;
      app.touchDragLastAt = app.now;
      if (std::abs(dy) > 6) app.touchDragMoved = true;
      if (app.touchDragMoved) {
        *list.scroll = clampInt(app.touchDragStartScroll -
                                    static_cast<int>(std::lround(dy * kGain)),
                                0, maxScroll);
        if (*list.scroll > maxScroll - 140) touchLoadMore(app, list.kind);
        app.dirty = true;
      }
      return true;
    }
    return true;
  }

  int touchKind = in.touchPressed ? touchKindAt(app, x, y) : 0;
  if (touchKind != 0) {
    TouchList list;
    if (touchListFor(app, touchKind, list)) {
      int sx = in.touchStartValid ? in.touchStartX : x;
      int sy = in.touchStartValid ? in.touchStartY : y;
      app.touchDragActive = true;
      app.touchDragMoved = false;
      app.touchDragStartX = sx;
      app.touchDragStartY = sy;
      app.touchDragStartScroll = *list.scroll;
      app.touchDragLastY = sy;
      app.touchDragLastAt = app.now;
      app.touchScrollVel = 0;
      app.touchScrollFling = false;
      app.touchListKind = touchKind;
      if (in.touchReleased) {
        app.touchDragActive = false;
        constexpr double kGain = 1.35;
        int dy = y - sy;
        if (std::abs(dy) > 6) {
          *list.scroll = clampInt(app.touchDragStartScroll -
                                      static_cast<int>(std::lround(dy * kGain)),
                                  0, touchMaxScroll(list));
          app.touchDragMoved = true;
          app.touchScrollFling = false;
        } else {
          touchOpenAt(app, list, sx, sy, app.touchDragStartScroll);
        }
        app.dirty = true;
      }
      return true;
    }
  }

  // Player comments: finger scroll, tap a comment to select/expand, and tap
  // the "load more" button at the bottom. This is a touch area independent of
  // the grid drag state above.
  if (app.page == Page::Player && app.rightTab == RT_COMMENTS &&
      !app.showQuality && !app.showKeyboard && !app.showLogin && !app.showAbout) {
    const int cpx = 476, cpy = PANEL + 24, cpw = 528, cph = 684;
    SDL_Rect view{cpx + 16, cpy + 66, cpw - 32, cph - 82 - 52};
    SDL_Rect more{cpx + 16, cpy + cph - 54, cpw - 32, 40};
    auto hitRow = [&](int sx, int sy) -> int {
      int ry = view.y + 8 - app.bodyScroll;
      int textW = 528 - 94;
      for (int i = 0; i < static_cast<int>(app.detail.comments.size()); ++i) {
        int h = commentHeight(app.canvas, app.detail.comments[i], textW,
                              app.detail.comments[i].expanded);
        if (sy >= ry - 4 && sy <= ry + h - 4) {
          if (sx >= view.x && sx <= view.x + view.w) return i;
          return -1;
        }
        ry += h;
        if (ry > view.y + view.h) break;
      }
      return -1;
    };
    auto inMore = [&](int sx, int sy) {
      return sx >= more.x && sx <= more.x + more.w && sy >= more.y && sy <= more.y + more.h;
    };
    if (app.commentTouchActive) {
      int maxScroll = commentsMaxScroll(app);
      if (in.touchReleased) {
        int dy = y - app.commentTouchStartY;
        bool moved = app.commentTouchMoved || std::abs(dy) > 6;
        app.commentTouchActive = false;
        app.commentTouchMoved = false;
        if (moved) {
          app.bodyScroll = clampInt(app.commentTouchStartScroll - dy, 0, maxScroll);
          double dt = std::max(0.016, app.now - app.commentTouchLastAt);
          double v = -static_cast<double>(y - app.commentTouchLastY) / dt;
          app.commentTouchVel = std::clamp(v, -3000.0, 3000.0);
          app.commentTouchFling = std::abs(app.commentTouchVel) > 120.0;
          if (app.bodyScroll >= maxScroll - 80) loadMoreComments(app);
        } else {
          int idx = hitRow(x, y);
          if (idx >= 0) {
            app.commentCursor = idx;
            if (app.detail.comments[idx].replies > 0) toggleCommentReplies(app, idx);
            app.dirty = true;
          }
        }
        return true;
      }
      if (in.touchDown) {
        int dy = y - app.commentTouchStartY;
        if (std::abs(dy) > 6) app.commentTouchMoved = true;
        if (app.commentTouchMoved) {
          app.bodyScroll = clampInt(app.commentTouchStartScroll - dy, 0, maxScroll);
          if (app.bodyScroll >= maxScroll - 80) loadMoreComments(app);
          app.dirty = true;
        }
        app.commentTouchLastY = y;
        app.commentTouchLastAt = app.now;
        return true;
      }
      return true;
    }
    if (in.touchPressed) {
      if (inMore(x, y)) {
        loadMoreComments(app);
        return true;
      }
      if (x >= view.x && x <= view.x + view.w && y >= view.y && y <= view.y + view.h) {
        app.commentTouchActive = true;
        app.commentTouchMoved = false;
        app.commentTouchStartY = y;
        app.commentTouchLastY = y;
        app.commentTouchStartScroll = app.bodyScroll;
        app.commentTouchLastAt = app.now;
        app.commentTouchVel = 0;
        app.commentTouchFling = false;
        if (in.touchReleased) {
          app.commentTouchActive = false;
          int dy = y - app.commentTouchStartY;
          if (std::abs(dy) > 6) {
            app.bodyScroll = clampInt(app.commentTouchStartScroll - dy, 0,
                                      commentsMaxScroll(app));
          } else {
            int idx = hitRow(x, y);
            if (idx >= 0) {
              app.commentCursor = idx;
              if (app.detail.comments[idx].replies > 0) toggleCommentReplies(app, idx);
            }
          }
          app.dirty = true;
        }
        return true;
      }
    }
  }

  if (!in.touchPressed) return false;
  if (y < PANEL) return false;

  if (app.showQuality) {
    SDL_Rect p{282, PANEL + 100, 460, 560};
    for (int i = 0; i < 6; ++i) {
      SDL_Rect r{p.x + 20, p.y + 74 + i * 76, p.w - 40, 64};
      if (x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h) {
        static const int optIndex[] = {5, 4, 0, 1, 2, 3};
        app.quality = optIndex[i];
        app.showQuality = false;
        app.notify(app.quality == 4 ? "已切换 4K（HEVC 优先，可能掉帧）"
                                    : (app.quality == 5 ? "自动：4K 码率 <4M 才用 4K" : "已切换清晰度（rkmpp）"));
        if (app.page == Page::Player) restartPlayback(app);
        return true;
      }
    }
    app.showQuality = false;
    return true;
  }
  if (app.page == Page::Player && app.rightTab == RT_ABOUT && !app.showKeyboard && !app.detail.pgc) {
    for (int i = 0; i < 4; ++i) {
      const SDL_Rect& r = app.aboutRects[i];
      if (r.w > 0 && x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h) {
        if (i == 2 && app.coinDisabled) {
          app.notify("投币已关闭：B站风控要求人机验证");
          return true;
        }
        if (i == 1) {
          if (!app.auth.logged()) {
            app.notify("请先登录后再一键三连");
            return true;
          }
          if (in.touchReleased) {  // 按下/抬起落在同一帧，按普通点赞处理
            toggleLike(app);
            return true;
          }
          app.tripleActive = true;
          app.tripleDone = false;
          app.tripleStart = app.now;
          app.tripleLastSeen = app.now;
          app.tripleX = x;
          app.tripleY = y;
          app.tripleRect = r;
          app.dirty = true;
          return true;
        }
        app.aboutAction = i;
        activateAboutAction(app);
        return true;
      }
    }
  }
  if (app.showKeyboard) {
    std::vector<std::vector<SDL_Rect>> rects;
    int px, py;
    kbGeom(px, py, rects);
    auto rows = kbRows();
    // 候选栏命中
    SDL_Rect kp{64, PANEL + 96, 896, 560};
    int cy = kp.y + 130;
    if (app.imeMode && !app.pinyinBuf.empty() && !app.cands.empty() &&
        y >= cy && y <= cy + 48) {
      const int perPage = 10, gap = 4;
      int page = app.candSel / perPage;
      int first = page * perPage;
      int cx = kp.x + 30;
      for (int j = 0; j < perPage && first + j < static_cast<int>(app.cands.size()); ++j) {
        const std::string& w = app.cands[first + j];
        int cw = std::clamp(app.canvas.measure(w, 22) + 16, 44, 120);
        SDL_Rect cr{cx, cy, cw, 48};
        if (x >= cr.x && x < cr.x + cr.w) {
          app.candSel = first + j;
          kbCommitPinyin(app);
          app.dirty = true;
          return true;
        }
        cx += cw + gap;
      }
    }
    for (size_t r = 0; r < rects.size(); ++r) {
      for (size_t k = 0; k < rects[r].size(); ++k) {
        const SDL_Rect& rr = rects[r][k];
        if (x >= rr.x && x <= rr.x + rr.w && y >= rr.y && y <= rr.y + rr.h) {
          const KbKey& key = rows[r][k];
          kbActivate(app, key.code, key.label);
          app.keyFocus = kbFlatIndex(static_cast<int>(r), static_cast<int>(k));
          return true;
        }
      }
    }
    return true;
  }

  if (app.page == Page::Player) {
    if (x < 76 && y < PANEL + 80) {
      go(app, playerBackPage(app));
      return true;
    }
    int centers[5] = {64, 152, 240, 328, 416};
    for (int i = 0; i < 5; ++i) {
      int dx = x - centers[i], dy = y - (PANEL + 236);
      if (dx * dx + dy * dy < 44 * 44) {
        app.playerFocus = i;
        app.zone = Zone::PlayerTransport;
        if (i == 2) togglePlayback(app);
        else if (i == 1) seekPlayback(app, -10);
        else if (i == 3) seekPlayback(app, 10);
        return true;
      }
    }

    // 左侧设置区：清晰度/倍速/弹幕/音量
    int sy = PANEL + 300;
    int srow = (y - (sy + 46)) / 72;
    if (y >= sy + 40 && srow >= 0 && srow < 5 && x < 464) {
      app.zone = Zone::PlayerSettings;
      app.playerSettingRow = srow;
      const std::vector<int> vis = visibleQualities(app);
      const int qw = qualityButtonWidth(static_cast<int>(vis.size()));
      static const double rates[] = {0.75, 1.0, 1.25, 1.5, 2.0};
      if (srow == 0 && x >= 108 && x < 108 + static_cast<int>(vis.size()) * (qw + 4)) {
        int qi = (x - 108) / (qw + 4);
        if (qi >= 0 && qi < static_cast<int>(vis.size())) applyQuality(app, vis[qi]);
      } else if (srow == 1 && x >= 108 && x < 108 + 5 * 68) {
        int ri = (x - 108) / 68;
        if (ri >= 0 && ri < 5) applyRate(app, rates[ri]);
      } else if (srow == 2 && x >= 108 && x < 266) {
        setDanmaku(app, x < 190);
      } else if (srow == 4) {
        static const int areas[] = {10, 25, 50, 75, 100};
        int ai = std::clamp((x - 108) / 58, 0, 4);
        setDanmakuArea(app, areas[ai]);
      } else if (srow == 3) {
        int target = std::clamp((x - 112) * 100 / 280, 0, 100);
        static double lastVolSet = -1;
        if (std::abs(target - app.volume) >= 1 && app.now - lastVolSet > 0.07) {
          lastVolSet = app.now;
          int got = setSystemVolume(target);
          app.volume = got >= 0 ? got : target;
          saveVolumePref(app.paths.data + "/volume.ini", app.volume);
          if (got < 0 && app.vid.active()) app.vid.setVolume(app.volume);
        }
      }
      app.dirty = true;
      return true;
    }

    // 右栏 tab
    SDL_Rect panel{476, PANEL + 24, 528, 684};
    if (x >= panel.x && y >= panel.y + 8 && y <= panel.y + 56) {
      int idx = (x - panel.x) / (panel.w / 4);
      if (idx >= 0 && idx < 4) {
        applyRightTab(app, idx);
        return true;
      }
    }
    // 右栏推荐/分P：点选即跳转
    if (y >= panel.y + 66 && x >= panel.x) {
      int viewY = panel.y + 66;
      if (app.rightTab == RT_RELATED && !app.detail.related.empty()) {
        int idx = (y - viewY - 6 + app.rightScroll) / 82;
        if (idx >= 0 && idx < static_cast<int>(app.detail.related.size())) {
          app.rightCursor = idx;
          openPlayer(app, app.detail.related[idx]);
          return true;
        }
      } else if (app.rightTab == RT_PARTS && !app.detail.parts.empty()) {
        int idx = (y - viewY - 6 + app.rightScroll) / 62;
        if (idx >= 0 && idx < static_cast<int>(app.detail.parts.size())) {
          app.rightCursor = idx;
          switchPart(app, idx);
          return true;
        }
      }
    }
    return false;
  }

  if (x < RAIL_W) {
    for (int i = 0; i < 6; ++i) {
      int iy = PANEL + 136 + i * 82;
      if (i == 5) iy = CANVAS_H - MODE_H - 78;
      if (y >= iy - 40 && y <= iy + 40) {
        app.rail = i;
        openRail(app);
        return true;
      }
    }
    return false;
  }

  if (app.page == Page::Dynamic) {
    return handleDynamicTouch(app, in);
  }
  if (app.page == Page::Dynamic) {
    if (app.dynShowImage) {
      app.dynShowImage = false;
      app.dirty = true;
      return true;
    }
    const int leftX = CONTENT_X, leftW = 430;
    const int top = PANEL + APPBAR_H + 18;
    if (x >= leftX && x <= leftX + leftW) {
      int yy = top + 10 - app.dynScroll;
      for (int i = 0; i < (int)app.dyns.size(); ++i) {
        int ch = dynCardHeight(app, app.dyns[i]);
        if (y >= yy && y <= yy + ch) {
          selectDynamic(app, i, false);
          ensureDynVisible(app);
          app.dirty = true;
          return true;
        }
        yy += ch + 10;
      }
    }
    return false;
  }

  if (app.page == Page::Home) {
    int tabW = CONTENT_W / 6;
    if (y >= PANEL + APPBAR_H && y < PANEL + APPBAR_H + TABS_H) {
      int idx = (x - CONTENT_X) / tabW;
      if (idx >= 0 && idx < 6) {
        app.homeTab = idx;
        app.gridFocus = 0;
        app.gridScroll = 0;
        loadHome(app, app.homeTab);
        return true;
      }
    }
    const auto& list = app.homeCards[app.homeTab];
    for (int i = 0; i < static_cast<int>(list.size()); ++i) {
      int row = i / COLS, col = i % COLS;
      SDL_Rect r{CONTENT_X + col * (CARD_W + GAP_X),
                 HOME_TOP - app.gridScroll + row * (CARD_H + GAP_Y), CARD_W, CARD_H};
      if (x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h) {
        openPlayer(app, list[i]);
        return true;
      }
    }
  } else if (app.page == Page::Search) {
    SDL_Rect box{CONTENT_X, PANEL + APPBAR_H + 18, CONTENT_W, 62};
    if (x >= box.x && x <= box.x + box.w && y >= box.y && y <= box.y + box.h) {
      app.showKeyboard = true;
      app.keyBuf = app.query;
      return true;
    }
    auto chips = hotChipRects(app);
    for (size_t i = 0; i < chips.size(); ++i) {
      if (x >= chips[i].x && x <= chips[i].x + chips[i].w && y >= chips[i].y &&
          y <= chips[i].y + chips[i].h) {
        app.query = hotWords()[i];
        runSearch(app);
        return true;
      }
    }
    if (app.searchDone) {
      int gridTop = PANEL + APPBAR_H + 96 + 44;
      for (int i = 0; i < static_cast<int>(app.results.size()); ++i) {
        int row = i / COLS, col = i % COLS;
        SDL_Rect r{CONTENT_X + col * (CARD_W + GAP_X),
                   gridTop - app.searchResultScroll + row * (CARD_H + GAP_Y), CARD_W, CARD_H};
        if (x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h) {
          openPlayer(app, app.results[i]);
          return true;
        }
      }
    }
  } else if (app.page == Page::Profile) {
    if (!app.auth.logged()) {
      SDL_Rect btn{CONTENT_X + 138, PANEL + APPBAR_H + 18 + 108, 132, 42};
      if (x >= btn.x && x <= btn.x + btn.w && y >= btn.y && y <= btn.y + btn.h) {
        app.zone = Zone::ProfileRows;
        app.profileRow = -1;
        startLogin(app);
        return true;
      }
    }
    int y0 = PANEL + APPBAR_H + 18 + 170 + 24;
    for (int i = 0; i < 3; ++i) {
      SDL_Rect r{CONTENT_X, y0 + i * 76, CONTENT_W, 66};
      if (x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h) {
        app.profileRow = i;
        app.zone = Zone::ProfileRows;
        if (i == 0) go(app, Page::History);
        else if (i == 1) go(app, Page::Favorites);
        else if (i == 2) go(app, Page::Settings);
        return true;
      }
    }
  } else if (app.page == Page::Settings) {
    SDL_Rect acct{CONTENT_X, PANEL + APPBAR_H + 16, CONTENT_W, 118};
    if (!app.auth.logged()) {
      SDL_Rect btn{acct.x + acct.w - 160, acct.y + 40, 136, 38};
      if (x >= btn.x && x <= btn.x + btn.w && y >= btn.y && y <= btn.y + btn.h) {
        app.zone = Zone::SettingsProfile;
        startLogin(app);
        return true;
      }
    }
    int y0 = acct.y + acct.h + 12;
    for (int i = 0; i < 10; ++i) {
      SDL_Rect r{CONTENT_X, y0 + i * 44, CONTENT_W, 38};
      if (x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h) {
        app.settingsRow = i;
        app.zone = Zone::SettingsRows;
        if (i == 9) openAbout(app);
        return true;
      }
    }
  }
  return false;
}

}  // namespace

void scrollDynToFocus(App& app) { ensureDynVisible(app); }
void selectDynAt(App& app, int idx) { selectDynamic(app, idx, false); }

void setRightTab(App& app, int tab) { applyRightTab(app, tab); }

void openSearchTab(App& app, int tab) {
  if (tab < 0 || tab > 3) return;
  app.searchTab = tab;
  if (tab > 0 && !app.searchOtherDone[tab - 1] && !app.searchOtherLoading[tab - 1])
    fetchSearchOther(app, tab, 1, false);
  app.searchResultFocus = 0;
  app.searchResultScroll = 0;
}

const std::vector<Card>& cardsFor(App& app, int tab) {
  static const std::vector<Card> empty;
  if (tab < 0 || tab > 5) return empty;
  return app.homeCards[tab];
}

void initAuth(App& app) {
  app.authLoading = true;
  bili::init(app.paths);
  app.auth.load(app.paths);
  bili::Auth auth = app.auth;
  app.tasks.post([&app, auth]() mutable {
    std::string err;
    if (!auth.hasBuvid()) bili::ensureBuvid(auth, &err);
    app.tasks.postMain([&app, auth, err] {
      app.auth = auth;
      app.authReady = true;
      app.authLoading = false;
      app.authErr = err;
      if (auth.hasBuvid() || auth.logged()) auth.save(app.paths);
      loadHome(app, app.homeTab);
      if (app.page == Page::History) loadHistory(app);
      if (auth.logged()) {
        bili::Auth a2 = auth;
        app.tasks.post([&app, a2] {
          Profile p;
          std::string e;
          bool ok = fetchNav(a2, p, e);
          app.tasks.postMain([&app, ok, p] {
            if (ok) {
              app.me = p;
              app.dirty = true;
            }
          });
        });
      }
      app.dirty = true;
    });
  });
}

static void appendUnique(std::vector<Card>& dst, const std::vector<Card>& src) {
  for (const auto& c : src) {
    bool dup = false;
    for (const auto& d : dst) {
      if (!c.bvid.empty() && c.bvid == d.bvid) { dup = true; break; }
      if (c.bvid.empty() && c.title == d.title && c.durationSec == d.durationSec) { dup = true; break; }
    }
    if (!dup) dst.push_back(c);
  }
}

static void fetchHomePage(App& app, int tab, int page, bool append) {
  if (tab < 0 || tab > 5) return;
#ifdef BILIRGDS_STRESS
  // 压测构建（-DBILIRGDS_STRESS）：列表由 BILIRGDS_STRESS_CARDS 注入，不联网
  if (getenv("BILIRGDS_STRESS_CARDS")) return;
#endif
  const int gen = ++app.homeGen[tab];
  const double startedAt = fq::nowSeconds();
  if (append) app.feedLoadingMore[tab] = true;
  else {
    app.homeLoading[tab] = true;
    app.homeError[tab] = false;
    app.homeErr[tab].clear();
  }
  bili::Auth auth = app.auth;
  auto job = [&app, tab, gen, auth, page, append, startedAt] {
    std::vector<Card> out;
    std::string err;
    bool ok = fetchFeed(auth, tab, out, err, page);
    app.tasks.postMain([&app, tab, gen, ok, out, err, page, append, startedAt] {
      if (gen != app.homeGen[tab]) return;
      if (append) app.feedLoadingMore[tab] = false;
      else app.homeLoading[tab] = false;
      fq::logInfo("home tab %d page %d %s n=%zu %.0fms", tab, page, ok ? "ok" : "fail",
                  out.size(), (fq::nowSeconds() - startedAt) * 1000.0);
      if (!ok) {
        if (append) {
          app.notify(std::string("加载更多失败：") + err);
          app.dirty = true;
          return;
        }
        app.homeError[tab] = true;
        app.homeErr[tab] = err;
        app.dirty = true;
        return;
      }
      if (append) {
        appendUnique(app.homeCards[tab], out);
        app.feedPage[tab] = page;
        app.feedHasMore[tab] = tab != 2 && out.size() >= 10;
      } else {
        std::string keepBvid;
        if (app.page == Page::Home && app.homeTab == tab &&
            app.gridFocus >= 0 && app.gridFocus < static_cast<int>(app.homeCards[tab].size())) {
          keepBvid = app.homeCards[tab][app.gridFocus].bvid;
        }
        app.homeCards[tab] = out;
        app.homeLoaded[tab] = true;
        app.feedPage[tab] = 1;
        app.feedHasMore[tab] = tab != 2 && out.size() >= 10;
        if (app.page == Page::Home && app.homeTab == tab && !out.empty()) {
          int idx = -1;
          if (!keepBvid.empty()) {
            for (int i = 0; i < static_cast<int>(out.size()); ++i) {
              if (out[i].bvid == keepBvid) { idx = i; break; }
            }
          }
          app.gridFocus = idx >= 0 ? idx : clampInt(app.gridFocus, 0, static_cast<int>(out.size()) - 1);
          const int row = app.gridFocus / 3;
          app.gridScroll = std::max(0, row - 1) * (CARD_H + GAP_Y);
        }
      }
      app.dirty = true;
    });
  };
  if (append) app.tasks.postFront(job); else app.tasks.post(job);
}

void loadHome(App& app, int tab, bool force) {
  if (tab < 0 || tab > 5) return;
  if (!force && (app.homeLoaded[tab] || app.homeLoading[tab])) return;
  fetchHomePage(app, tab, 1, false);
}

void loadMoreHome(App& app) {
  int tab = app.homeTab;
  if (tab < 0 || tab > 5) return;
  if (app.feedLoadingMore[tab] || app.homeLoading[tab]) return;
  if (!app.feedHasMore[tab]) return;
  fq::logInfo("loadMoreHome tab=%d focus=%d n=%zu page=%d", tab, app.gridFocus,
              app.homeCards[tab].size(), app.feedPage[tab]);
  fetchHomePage(app, tab, app.feedPage[tab] + 1, true);
}

static void fetchSearchPage(App& app, const std::string& q, int page, bool append) {
  const int gen = ++app.searchGen;
  if (append) app.searchLoadingMore = true;
  else {
    app.searchLoading = true;
    app.searchError = false;
    app.searchErr.clear();
    app.searchDone = true;
  }
  bili::Auth auth = app.auth;
  app.tasks.post([&app, q, gen, auth, page, append] {
    std::vector<Card> out;
    int num = 0;
    std::string err;
    bool ok = searchVideos(auth, q, out, num, err, page);
    app.tasks.postMain([&app, gen, ok, out, err, page, append] {
      if (gen != app.searchGen) return;
      if (append) app.searchLoadingMore = false;
      else app.searchLoading = false;
      app.searchError = !ok && !append;
      app.searchErr = err;
      if (ok) {
        if (append) appendUnique(app.results, out);
        else {
          app.results = out;
          app.searchPage = 1;
          app.searchResultFocus = 0;
          app.searchResultScroll = 0;
        }
        app.searchPage = page;
        app.searchHasMore = out.size() >= 10;
      } else if (append) {
        app.notify(std::string("搜索更多失败：") + err);
      }
      app.dirty = true;
    });
  });
}

static void fetchSearchOther(App& app, int tab, int page, bool append) {
  if (tab < 1 || tab > 3) return;
  const int i = tab - 1;
  const int gen = ++app.searchOtherGen[i];
  app.searchOtherLoading[i] = true;
  if (!append) { app.searchOtherError[i] = false; app.searchOtherErr[i].clear(); }
  bili::Auth auth = app.auth;
  std::string q = app.query;
  app.tasks.post([&app, i, tab, q, gen, page, append, auth] {
    std::vector<Card> out;
    int num = 0;
    std::string err;
    bool ok = tab == 1 ? searchUsers(auth, q, out, num, err, page)
            : tab == 2 ? searchPgc(auth, q, out, num, err, page)
                       : searchLives(auth, q, out, num, err, page);
    app.tasks.postMain([&app, i, gen, ok, out, err, page, append] {
      if (gen != app.searchOtherGen[i]) return;
      app.searchOtherLoading[i] = false;
      if (ok) {
        if (append) {
          for (const auto& c : out) {
            bool dup = false;
            for (const auto& x : app.searchOther[i])
              if ((!c.bvid.empty() && x.bvid == c.bvid) || (c.roomId && x.roomId == c.roomId) ||
                  (c.seasonId && x.seasonId == c.seasonId) || (c.mid && x.mid == c.mid)) { dup = true; break; }
            if (!dup) app.searchOther[i].push_back(c);
          }
        } else {
          app.searchOther[i] = out;
        }
        app.searchOtherPage[i] = page;
        app.searchOtherDone[i] = true;
        app.searchOtherHasMore[i] = out.size() >= 10;
        if (app.searchTab == i + 1) { app.searchResultFocus = 0; app.searchResultScroll = 0; }
      } else {
        app.searchOtherError[i] = true;
        app.searchOtherErr[i] = err;
      }
      app.dirty = true;
    });
  });
}

static void switchSearchTab(App& app, int dir) {
  if (!app.searchDone) return;
  app.searchTab = (app.searchTab + dir + 4) % 4;
  if (app.searchTab > 0) {
    int i = app.searchTab - 1;
    if (!app.searchOtherDone[i] && !app.searchOtherLoading[i]) fetchSearchOther(app, app.searchTab, 1, false);
  }
  app.searchResultFocus = 0;
  app.searchResultScroll = 0;
  app.zone = Zone::SearchResults;
  app.dirty = true;
}

void loadSearch(App& app) {
  const std::string q = app.query;
  if (q.empty()) return;
  fetchSearchPage(app, q, 1, false);
}

void loadMoreSearch(App& app) {
  if (app.searchLoading || app.searchLoadingMore || !app.searchHasMore) return;
  if (app.query.empty() || !app.searchDone) return;
  fetchSearchPage(app, app.query, app.searchPage + 1, true);
}

void loadDetail(App& app, const Card& card) {
  const int gen = ++app.detailGen;
  app.detail = Detail{};
  app.tabCommentsLoading = app.tabCommentsLoaded = false;
  app.tabRelatedLoading = app.tabRelatedLoaded = false;
  app.rightCursor = 0;
  app.rightScroll = 0;
  app.bodyScroll = 0;
  app.commentPage = 1;
  app.commentHasMore = false;
  app.commentLoadingMore = false;
  app.detail.loading = true;
  bili::Auth auth = app.auth;
  const bool isPgc = card.pgc;
  const long long seasonId = card.seasonId;
  app.tasks.post([&app, card, gen, auth, isPgc, seasonId] {
    Detail d;
    std::string err;
    fq::logInfo("detail start bvid=%s pgc=%d season=%lld", card.bvid.c_str(), isPgc ? 1 : 0, seasonId);
    bool ok = isPgc ? fetchPgcDetail(auth, seasonId, d, err) : fetchDetail(auth, card, d, err);
    fq::logInfo("detail done ok=%d err=%s parts=%d comments=%d related=%d",
                ok ? 1 : 0, err.c_str(), (int)d.parts.size(),
                (int)d.comments.size(), (int)d.related.size());
    app.tasks.postMain([&app, gen, ok, d, err, isPgc, seasonId]() mutable {
      if (gen != app.detailGen) return;
      d.loading = false;
      d.err = err;
      if (!ok) {
        d.loaded = false;
        app.cur.title = "详情加载失败";
        app.cur.meta = err;
      }
      app.detail = d;
      if (d.loaded) {
        if (d.duration > 0) {
          app.cur.durationSec = d.duration;
          app.dur = d.duration;
        }
        if (!d.desc.empty()) app.cur.desc = d.desc;
        if (!d.title.empty()) app.cur.title = d.title;
        if (!d.author.empty()) app.cur.up = d.author;
        if (!d.cover.empty()) app.cur.cover = d.cover;
        if (!d.meta.empty()) app.cur.meta = d.meta;
        if (d.play > 0) app.cur.play = d.play;
        if (d.danmaku > 0) app.cur.danmaku = d.danmaku;
        if (d.pubdate > 0) app.cur.pubdate = d.pubdate;
        app.cur.cid = d.cid > 0 ? d.cid : app.cur.cid;
        app.cur.aid = d.aid > 0 ? d.aid : app.cur.aid;
        if (d.pgc && !d.parts.empty() && d.pageIndex >= 0 &&
            d.pageIndex < static_cast<int>(d.parts.size()))
          app.cur.bvid = d.parts[d.pageIndex].bvid;
        app.cur.pgc = isPgc;
        app.cur.seasonId = seasonId;
        if (d.resumeSeconds > 0 && app.pos < 1 && !app.vid.active()) {
          int resume = d.resumeSeconds;
          if (d.duration > 0 && resume >= d.duration - 3) resume = 0;
          if (resume > 0) {
            fq::logInfo("resume %s at %ds", app.cur.bvid.c_str(), resume);
            app.pos = resume;
          }
        }
        ensureDanmaku(app, app.cur.cid);
        if (!d.pgc) loadInteraction(app);
        if (app.page == Page::Player && (d.pgc ? d.epId > 0 : !app.cur.bvid.empty())) loadPlay(app);
        ensureTabData(app, app.rightTab);
      }
      app.dirty = true;
    });
  });
}

static void fetchHistoryPage(App& app, bool append) {
  if (!app.auth.logged()) return;
  const int gen = ++app.historyGen;
  if (append) app.historyLoadingMore = true;
  else {
    app.historyLoading = true;
    app.historyError = false;
  }
  bili::Auth auth = app.auth;
  long long maxCursor = append ? app.historyMax : 0;
  long long viewAt = append ? app.historyViewAt : 0;
  app.tasks.post([&app, gen, auth, maxCursor, viewAt, append] {
    std::vector<Card> out;
    std::string err;
    long long nextMax = 0, nextView = 0;
    bool hasMore = false;
    bool ok = fetchHistory(auth, out, err, maxCursor, viewAt, &nextMax, &nextView, &hasMore);
    app.tasks.postMain([&app, gen, ok, out, err, nextMax, nextView, hasMore, append] {
      if (gen != app.historyGen) return;
      if (append) app.historyLoadingMore = false;
      else app.historyLoading = false;
      app.historyError = !ok && !append;
      app.historyErr = err;
      if (ok) {
        if (append) appendUnique(app.historyCards, out);
        else {
          app.historyCards = out;
          app.historyLoaded = true;
          app.histFocus = 0;
          app.histScroll = 0;
        }
        app.historyMax = nextMax;
        app.historyViewAt = nextView;
        app.historyHasMore = hasMore;
        app.historyPage = append ? app.historyPage + 1 : 1;
        fq::logInfo("history page %d n=%zu total=%zu more=%d", app.historyPage, out.size(),
                    app.historyCards.size(), (int)hasMore);
      } else if (append) {
        app.notify(std::string("加载更多历史失败：") + err);
      }
      app.dirty = true;
    });
  });
}

void loadHistory(App& app, bool force) {
  if (!force && (app.historyLoaded || app.historyLoading)) return;
  if (!app.auth.logged()) {
    app.historyLoaded = true;
    app.historyError = true;
    app.historyErr = "登录后可查看历史记录";
    app.dirty = true;
    return;
  }
  app.historyMax = 0;
  app.historyViewAt = 0;
  fetchHistoryPage(app, false);
}

void loadMoreHistory(App& app) {
  if (app.historyLoading || app.historyLoadingMore || !app.historyHasMore) return;
  if (!app.historyLoaded) return;
  fetchHistoryPage(app, true);
}

void startLogin(App& app) {
  app.showLogin = true;
  app.loginState = 1;
  app.loginErr.clear();
  app.loginMsg = "正在获取二维码…";
  const int gen = ++app.loginGen;
  app.tasks.post([&app, gen] {
    bili::QrLogin q;
    std::string err;
    bool ok = bili::qrStart(q, &err);
    app.tasks.postMain([&app, gen, ok, q, err]() mutable {
      if (gen != app.loginGen) return;
      if (!ok) {
        app.loginState = 6;
        app.loginMsg = "获取二维码失败";
        app.loginErr = err;
      } else {
        app.qr = q;
        app.loginState = 2;
        app.loginMsg = "请用 B 站手机客户端扫码";
        app.loginNextPoll = app.now + 2.0;
      }
      app.dirty = true;
    });
  });
  app.dirty = true;
}

void pollLogin(App& app) {
  if (!app.showLogin || (app.loginState != 2 && app.loginState != 3)) return;
  if (app.now < app.loginNextPoll) return;
  app.loginNextPoll = app.now + 2.0;
  const int gen = app.loginGen;
  bili::QrLogin q = app.qr;
  bili::Auth auth = app.auth;
  app.tasks.post([&app, gen, q, auth]() mutable {
    std::string err;
    int st = bili::qrPoll(q, auth, &err);
    app.tasks.postMain([&app, gen, st, auth, err]() mutable {
      if (gen != app.loginGen || !app.showLogin) return;
      if (st == 0) {
        app.loginState = 2;
      } else if (st == 1) {
        app.loginState = 3;
        app.loginMsg = "已扫码，请在手机上确认";
      } else if (st == 2) {
        app.loginState = 4;
        app.loginMsg = "登录成功";
        app.auth = auth;
        app.auth.save(app.paths);
        bili::Auth a2 = auth;
        app.tasks.post([&app, a2] {
          Profile p;
          std::string e;
          bool ok = fetchNav(a2, p, e);
          app.tasks.postMain([&app, ok, p]() mutable {
            if (ok) app.me = p;
            app.dirty = true;
          });
        });
        app.showLogin = false;
        app.loginState = 0;
        app.notify("登录成功");
        loadHistory(app, true);
        loadFavorites(app, true);
      } else if (st == 3) {
        app.loginState = 5;
        app.loginMsg = "二维码已失效";
        app.loginErr = "按 A 重新获取";
      } else {
        app.loginState = 6;
        app.loginMsg = "登录轮询失败";
        app.loginErr = err;
      }
      app.dirty = true;
    });
  });
}

static void fetchFavoritesPage(App& app, int page, bool append) {
  const int gen = ++app.favGen;
  if (append) app.favLoadingMore = true;
  else {
    app.favLoading = true;
    app.favError = false;
    app.favErr.clear();
  }
  bili::Auth auth = app.auth;
  app.tasks.post([&app, gen, auth, page, append] {
    std::vector<Card> out;
    std::string err;
    bool ok = fetchFavorites(auth, out, err, page);
    app.tasks.postMain([&app, gen, ok, out, err, page, append] {
      if (gen != app.favGen) return;
      if (append) app.favLoadingMore = false;
      else app.favLoading = false;
      app.favError = !ok && !append;
      app.favErr = err;
      if (ok) {
        if (append) appendUnique(app.favCards, out);
        else {
          app.favCards = out;
          app.favLoaded = true;
          app.favFocus = 0;
          app.favScroll = 0;
        }
        app.favPage = page;
        app.favHasMore = out.size() >= 10;
      } else if (append) {
        app.notify(std::string("加载更多收藏失败：") + err);
      }
      app.dirty = true;
    });
  });
}

void loadFavorites(App& app, bool force) {
  if (!force && (app.favLoaded || app.favLoading)) return;
  if (!app.auth.logged()) {
    app.favCards.clear();
    app.favLoaded = true;
    app.favError = true;
    app.favErr = "登录后可查看我的收藏";
    app.dirty = true;
    return;
  }
  app.favPage = 1;
  fetchFavoritesPage(app, 1, false);
}

void loadMoreFavorites(App& app) {
  if (app.favLoading || app.favLoadingMore || !app.favHasMore) return;
  if (!app.favLoaded) return;
  fetchFavoritesPage(app, app.favPage + 1, true);
}

// ---------------------------------------------------------------- 动态
void loadDynComments(App& app, bool force) {
  if (app.dyns.empty()) return;
  app.dynFocus = clampInt(app.dynFocus, 0, (int)app.dyns.size() - 1);
  const Dynamic& dy = app.dyns[app.dynFocus];
  if (!force && app.dynCommentLoaded && app.dynCommentOid == dy.commentOid) return;
  if (app.dynCommentLoading && app.dynCommentOid == dy.commentOid) return;
  app.dynCommentOid = dy.commentOid;
  app.dynCommentType = dy.commentType;
  app.commentCtxType = dy.commentType;
  app.commentCtxOid = dy.commentOid;
  app.dynComments.clear();
  app.dynCommentTotal = 0;
  app.dynCommentCursor = 0;
  app.dynCommentScroll = 0;
  app.dynCommentLoaded = false;
  app.dynCommentLoading = true;
  app.dynCommentErr.clear();
  int gen = ++app.dynCommentGen;
  bili::Auth auth = app.auth;
  int type = dy.commentType;
  long long oid = dy.commentOid;
  std::string name = dy.user;
  app.tasks.post([&app, auth, type, oid, gen, name] {
    std::vector<Comment> list;
    int total = 0;
    std::string err;
    bool ok = oid > 0 && fetchCommentsFor(auth, type, oid, list, total, err);
    app.tasks.postMain([&app, ok, list = std::move(list), total, err, gen, name]() mutable {
      if (gen != app.dynCommentGen) return;
      app.dynCommentLoading = false;
      app.dynCommentLoaded = true;
      if (!ok) {
        app.dynCommentErr = err.empty() ? "评论加载失败" : err;
        // B 站对短时间大量评论请求会返回 -412。只自动退避重试一次，避免越试越封。
        if (app.dynCommentRetry < 1 && app.dynCommentErr.find("banned") != std::string::npos) {
          ++app.dynCommentRetry;
          app.dynCommentLoaded = false;
          app.dynCommentPending = true;
          app.dynCommentDue = app.now + 5.0;
          app.dynCommentErr = "评论被限流，稍后自动重试…";
        }
      } else {
        app.dynComments = std::move(list);
        app.dynCommentTotal = total;
        if (app.dynComments.empty()) app.dynCommentErr = "暂无评论";
      }
      fq::logInfo("dynamic comments %s oid=%lld n=%d err=%s", name.c_str(), app.dynCommentOid,
                  (int)app.dynComments.size(), app.dynCommentErr.c_str());
      app.dirty = true;
    });
  });
}

void selectDynamic(App& app, int idx, bool force) {
  if (app.dyns.empty()) return;
  idx = clampInt(idx, 0, (int)app.dyns.size() - 1);
  bool changed = idx != app.dynFocus || app.dynCommentOid != app.dyns[idx].commentOid;
  app.dynFocus = idx;
  app.dynImage = 0;
  if (!(changed || force)) return;
  if (force) {
    app.dynCommentPending = false;
    loadDynComments(app, true);
    return;
  }
  // 按上下键会连续经过多条动态；先清空右栏并防抖 0.35s，停下后只发一次评论请求，
  // 避免快速翻动时把 /x/v2/reply 打成 -412。
  const Dynamic& dy = app.dyns[idx];
  ++app.dynCommentGen;
  app.dynCommentOid = dy.commentOid;
  app.dynCommentType = dy.commentType;
  app.dynCommentLoading = false;
  app.dynCommentLoaded = false;
  app.dynCommentErr.clear();
  app.dynComments.clear();
  app.dynCommentTotal = 0;
  app.dynCommentCursor = 0;
  app.dynCommentScroll = 0;
  app.dynCommentPending = true;
  app.dynCommentDue = app.now + 0.35;
  app.dynCommentRetry = 0;
  app.dirty = true;
}

void appendDynamics(std::vector<Dynamic>& dst, const std::vector<Dynamic>& src) {
  for (const Dynamic& d : src) {
    bool dup = false;
    for (const Dynamic& old : dst)
      if (!d.id.empty() && old.id == d.id) { dup = true; break; }
    if (!dup) dst.push_back(d);
  }
}

void fetchDynamicsPage(App& app, int page, bool append) {
  if (!app.auth.logged()) return;
  if (append) {
    if (app.dynLoadingMore || !app.dynHasMore) return;
    app.dynLoadingMore = true;
  } else {
    app.dynLoading = true;
    app.dynError = false;
    app.dynErr.clear();
  }
  int gen = ++app.dynGen;
  bili::Auth auth = app.auth;
  long long offset = append ? app.dynOffset : 0;
  app.tasks.post([&app, auth, gen, page, append, offset] {
    std::vector<Dynamic> list;
    std::string err;
    long long nextOffset = 0;
    bool hasMore = true;
    bool ok = fetchDynamics(auth, list, err, page, offset, &nextOffset, &hasMore);
    app.tasks.postMain([&app, ok, list = std::move(list), err, gen, page, append, nextOffset,
                        hasMore]() mutable {
      if (gen != app.dynGen) return;
      if (append) app.dynLoadingMore = false;
      else app.dynLoading = false;
      if (!ok) {
        if (!append) {
          app.dynLoaded = true;
          app.dynError = true;
          app.dynErr = err.empty() ? "动态加载失败" : err;
        }
        app.dirty = true;
        return;
      }
      app.dynOffset = nextOffset;
      if (append) {
        size_t before = app.dyns.size();
        appendDynamics(app.dyns, list);
        app.dynPage = page;
        app.dynHasMore = hasMore && app.dyns.size() > before;
      } else {
        int keepFocus = app.dynFocus;
        int keepScroll = app.dynScroll;
        app.dyns = std::move(list);
        app.dynPage = 1;
        app.dynHasMore = hasMore;
        app.dynFocus = clampInt(keepFocus, 0, std::max(0, (int)app.dyns.size() - 1));
        app.dynScroll = keepScroll;
        app.dynError = false;
        app.dynLoaded = true;
        if (!app.dyns.empty()) {
          ensureDynVisible(app);
          selectDynamic(app, app.dynFocus, true);
        }
      }
      fq::logInfo("dynamic feed page=%d append=%d total=%d more=%d err=%s", page,
                  append ? 1 : 0, (int)app.dyns.size(), app.dynHasMore ? 1 : 0,
                  app.dynErr.c_str());
      app.dirty = true;
    });
  });
}

void loadDynamics(App& app, bool force) {
  if (!force && (app.dynLoaded || app.dynLoading)) return;
  if (!app.auth.logged()) {
    app.dyns.clear();
    app.dynLoaded = true;
    app.dynError = true;
    app.dynErr = "登录后可查看关注动态";
    app.dirty = true;
    return;
  }
  app.dynPage = 1;
  app.dynOffset = 0;
  app.dynHasMore = true;
  app.dynLoadingMore = false;
  fetchDynamicsPage(app, 1, false);
}

void loadMoreDynamics(App& app) {
  if (!app.dynLoaded || app.dynLoading || app.dynLoadingMore || !app.dynHasMore) return;
  if (app.dyns.empty()) return;
  fetchDynamicsPage(app, app.dynPage + 1, true);
}

// ---------------------------------------------------------------- 播放内核
static int qnForQuality(int q) {
  switch (q) {
    case 5: return 120;  // 自动：先请求最高，playurl 内按码率决定是否降到 1080P60
    case 4: return 120;  // 4K
    case 0: return 116;  // 1080P60
    case 1: return 80;   // 1080P
    case 2: return 74;   // 720P60
    default: return 32;  // 480P
  }
}

static bool headlessVideo() {
  // Banana DRM backend also uses SDL_VIDEODRIVER=dummy for its software canvas;
  // only an explicit no-panels request is headless.
  return getenv("BILIRGDS_NO_PANELS") != nullptr;
}

void stopPlayback(App& app) {
  app.plat.setVideoActive(false);
  if (app.vid.active()) app.vid.stop();
  dropDanmakuFile(app);
  app.vidReady = false;
  app.playLoading = false;
  app.playing = false;
}

// 心跳上报：让 B 站历史记录/续播进度同步（每 12s 或强制时）
void reportHistoryNow(App& app, bool force) {
  if (app.page != Page::Player || !app.auth.logged() || app.detail.pgc) return;
  if (app.cur.aid <= 0 || app.cur.cid <= 0 || app.cur.bvid.empty()) return;
  int pos = static_cast<int>(app.pos);
  if (pos < 1) return;
  if (!force && app.now - app.lastHistReport < 12 && std::abs(pos - app.lastHistPos) < 3) return;
  app.lastHistReport = app.now;
  app.lastHistPos = pos;
  bili::Auth auth = app.auth;
  long long aid = app.cur.aid, cid = app.cur.cid;
  std::string bvid = app.cur.bvid;
  int dur = static_cast<int>(app.dur > 0 ? app.dur : app.cur.durationSec);
  app.tasks.post([auth, aid, cid, bvid, pos, dur] {
    std::string err;
    if (!reportProgress(auth, aid, cid, bvid, pos, dur, err))
      fq::logWarn("history report failed: %s", err.c_str());
  });
}

void startVideo(App& app, const PlayInfo& info, double startPos) {
  app.playInfo = info;
  app.playLoading = false;
  app.vidReady = false;
  app.endNotified = false;
  app.vidErr.clear();
  if (info.duration > 0) app.dur = info.duration;
  fq::logInfo("play frame-url=%s", info.videoUrl.c_str());
  if (headlessVideo()) {
    app.vidReady = true;
    app.vid.firstFrame = true;
    app.vid.fsReady = true;
    app.playing = true;
    app.pos = app.demoPos > 0 ? app.demoPos : startPos;
    app.notify("演示模式：跳过 mpv（headless）");
    app.dirty = true;
    return;
  }
  std::string err;
  app.vid.setDisplay(app.plat.display());
  if (app.vid.start(app.paths, info.videoUrl, info.audioUrl, info.hwdec, startPos, app.dmPath,
                    &err, info.height >= 2000)) {
    app.plat.setVideoActive(true);
    app.vidReady = true;
    // 音量统一交给系统 sink（Master），mpv 保持 100%，避免双重衰减
    setSystemVolume(app.volume);
    app.vid.setVolume(100);
    app.vid.setSpeed(app.playRate);
    app.vid.setSubtitleVisible(app.danmaku);
    app.vid.pause(false);
    app.playing = true;
    char msg[160];
    snprintf(msg, sizeof(msg), "%s · %dx%d@%.0f · %s", info.hwdec ? "rkmpp 零拷贝" : "软解",
             info.width, info.height, info.fps, info.codecs.c_str());
    app.notify(msg);
  } else {
    app.vidErr = err;
    app.playing = false;
    app.notify("播放启动失败：" + err);
  }
  app.dirty = true;
}

void ensureDanmaku(App& app, long long cid) {
  if (cid <= 0) return;
  if (app.dmCid == cid && (app.dmLoaded || app.dmLoading)) return;
  app.dmCid = cid;
  app.dmLoaded = false;
  app.dmLoading = true;
  app.dmPath.clear();
  app.dmErr.clear();
  const int gen = ++app.dmGen;
  const int area = app.danmakuArea;
  std::string dmDir = app.paths.cache + "/danmaku";
  ::mkdir(app.paths.cache.c_str(), 0755);
  ::mkdir(dmDir.c_str(), 0755);
  std::string path = dmDir + "/" + std::to_string(cid) + ".ass";
  app.tasks.post([&app, gen, cid, path, area] {
    std::vector<DanmakuItem> items;
    std::string err;
    bool ok = fetchDanmaku(cid, items, err);
    if (ok) ok = writeDanmakuAss(path, items, area, err);
    fq::logInfo("danmaku cid=%lld ok=%d items=%d err=%s", cid, ok ? 1 : 0,
                (int)items.size(), err.c_str());
    app.tasks.postMain([&app, gen, ok, path, err, items, area] {
      if (gen != app.dmGen) return;
      app.dmLoading = false;
      app.dmLoaded = ok;
      app.dmErr = err;
      if (ok) {
        app.dmPath = path;
        app.dmItems = items;
        if (app.danmakuArea != area) {
          std::string werr;
          writeDanmakuAss(path, app.dmItems, app.danmakuArea, werr);
        }
        if (app.vid.active()) {
          app.vid.addSubtitle(path);
          app.vid.setSubtitleVisible(app.danmaku);
        }
      }
      app.dirty = true;
    });
  });
}

void setDanmakuArea(App& app, int percent) {
  static const int areas[] = {10, 25, 50, 75, 100};
  int v = areas[4];
  for (int a : areas) if (a == percent) v = a;
  app.danmakuArea = v;
  saveDanmakuAreaPref(app.paths.data + "/danmaku.ini", v);
  if (app.dmLoaded && !app.dmPath.empty() && !app.dmItems.empty()) {
    std::string err;
    if (writeDanmakuAss(app.dmPath, app.dmItems, app.danmakuArea, err) &&
        app.vid.active()) {
      app.vid.reloadSubtitle();
    }
  }
  app.notify("弹幕显示区域：顶部 " + std::to_string(app.danmakuArea) + "%");
  app.dirty = true;
}

void setDanmaku(App& app, bool on) {
  app.danmaku = on;
  if (app.vid.active()) {
    if (on && !app.vid.subAdded && !app.dmPath.empty()) app.vid.addSubtitle(app.dmPath);
    app.vid.setSubtitleVisible(on);
  }
  if (on && !app.dmLoaded && !app.dmLoading) ensureDanmaku(app, app.cur.cid);
  if (on && app.dmLoading) app.notify("弹幕加载中…");
  else app.notify(on ? "弹幕已开启" : "弹幕已关闭");
  app.dirty = true;
}

void loadPlay(App& app) {
  if (app.playLoading) return;
  const bool pgc = app.detail.pgc && app.detail.epId > 0;
  if (!pgc && (app.cur.bvid.empty() || app.cur.cid <= 0)) {
    app.vidErr = "没有播放地址（直播/详情未加载）";
    return;
  }
  if (pgc && app.cur.cid <= 0) {
    app.vidErr = "番剧选集没有 cid";
    return;
  }
  const int gen = ++app.playGen;
  app.playLoading = true;
  app.vidErr.clear();
  const double startPos = app.pos;
  bili::Auth auth = app.auth;
  const std::string bvid = app.cur.bvid;
  const long long cid = app.cur.cid;
  const long long epId = app.detail.epId;
  int qn = qnForQuality(app.quality);
  bool autoQ = app.quality == 5;
  // 4K 解码+封面/弹幕内存峰值会触发 OOM（曾把 Weston 杀掉）。可用内存不足时
  // 直接降到 1080P60，避免“播 4K 把整机搞挂”。
  long readMemAvailableMB();
  const long memMb = readMemAvailableMB();
  if (qn >= 120 && memMb > 0 && memMb < 350) {
    qn = 116;
    autoQ = false;
    fq::logInfo("playurl memory guard: avail=%ldM < 350M, cap at 1080P60", memMb);
  }
  app.tasks.post([&app, gen, auth, bvid, cid, epId, pgc, qn, autoQ, startPos] {
    PlayInfo info;
    std::string err;
    bool ok = pgc ? fetchPgcPlayInfo(auth, epId, qn, info, &err, autoQ)
                  : fetchPlayInfo(auth, bvid, cid, qn, info, &err, autoQ);
    fq::logInfo("playurl ok=%d qn=%d %dx%d fps=%.1f hwdec=%d err=%s", ok ? 1 : 0,
                info.qn, info.width, info.height, info.fps, info.hwdec ? 1 : 0, err.c_str());
    app.tasks.postMain([&app, gen, ok, info, err, startPos]() mutable {
      if (gen != app.playGen) return;
      app.playLoading = false;
      if (!ok) {
        app.vidErr = err.empty() ? "取播放地址失败" : err;
        app.notify("播放地址失败：" + app.vidErr);
        app.dirty = true;
        return;
      }
      app.playInfo = info;
      if (app.quality == app.defaultQuality) {
        int eff = resolveEffectiveQuality(info, app.defaultQuality);
        if (eff != app.defaultQuality) {
          app.qualityFallback = eff;
          app.quality = eff;
          app.notify(std::string("默认清晰度不可用，已切到 ") + qualityLabel(eff));
        }
      }
      startVideo(app, info, startPos);
    });
  });
}

void restartPlayback(App& app) {
  double pos = app.pos;
  stopPlayback(app);
  app.pos = pos;
  loadPlay(app);
}

void togglePlayback(App& app) {
  // 播完/进度到结尾：A 从头重播（即使 mpv 进程尚未完全退出）
  if (app.vid.ended || (app.dur > 0 && app.pos >= app.dur - 0.5)) {
    app.vid.ended = false;
    app.vid.stop();
    if (app.cur.cid > 0 && app.dmPath.empty()) ensureDanmaku(app, app.cur.cid);
    app.pos = 0;
    loadPlay(app);
    return;
  }
  if (app.vid.active()) {
    bool nextPaused = !app.vid.paused;
    app.vid.pause(nextPaused);
    app.playing = !nextPaused;
    if (nextPaused) reportHistoryNow(app, true);
    app.dirty = true;
    return;
  }
  if (headlessVideo()) {
    app.playing = !app.playing;
    app.dirty = true;
    return;
  }
  loadPlay(app);
}

void seekPlayback(App& app, double delta) {
  double next = std::max(0.0, std::min(app.dur, app.pos + delta));
  app.pos = next;
  if (app.vid.active()) app.vid.seek(next);
  app.dirty = true;
}

void go(App& app, Page p) {
  const Page from = app.page;
  if (app.page == Page::Player && p != Page::Player) {
    reportHistoryNow(app, true);
    stopPlayback(app);
  }
  fq::logInfo("go page=%d (from %d)", static_cast<int>(p), static_cast<int>(app.page));
  app.page = p;
  // Page changes invalidate every GPU layer; otherwise a full-page layer from
  // Settings can keep covering the next page (and vice versa).
  app.glesTopLayer = GlesLayer{};
  app.glesChromeLayer = GlesLayer{};
  app.glesCardsLayer = GlesLayer{};
  app.glesOverlayLayer = GlesLayer{};
  if (p == Page::Dynamic) loadDynamics(app, false);
  if (p == Page::Home) app.rail = 0;
  else if (p == Page::Dynamic) app.rail = 1;
  else if (p == Page::Search) app.rail = 2;
  else if (p == Page::History) app.rail = 3;
  else if (p == Page::Favorites) app.rail = 4;
  else if (p == Page::Settings) app.rail = 5;
  app.zone = p == Page::Player ? Zone::PlayerTransport : Zone::Rail;
  if (p == Page::Dynamic && from == Page::Player && app.dynReturnValid) {
    // 从播放页返回动态：恢复原动态、滚动与选中的图片
    app.dynFocus = clampInt(app.dynReturnFocus, 0,
                            std::max(0, (int)app.dyns.size() - 1));
    app.dynScroll = app.dynReturnScroll;
    app.dynImage = app.dynReturnImage;
    app.zone = Zone::DynamicFeed;
    app.dynReturnValid = false;
  }
  if (p == Page::Home && from == Page::Player && app.playerReturn == Page::Home &&
      app.homeReturnValid) {
    // 从播放页返回：保持原 tab / 焦点卡 / 滚动位置
    const int n = static_cast<int>(app.homeCards[app.homeReturnTab].size());
    app.homeTab = app.homeReturnTab;
    app.gridFocus = clampInt(app.homeReturnFocus, 0, std::max(0, n - 1));
    app.gridScroll = app.homeReturnScroll;
    app.zone = Zone::Grid;
    app.homeReturnValid = false;
  }
  if (p == Page::History && from == Page::Player && app.histReturnValid) {
    const int n = static_cast<int>(app.historyCards.size());
    app.histFocus = clampInt(app.histReturnFocus, 0, std::max(0, n - 1));
    app.histScroll = app.histReturnScroll;
    app.zone = Zone::Grid;
    app.histReturnValid = false;
  }
  if (p == Page::Favorites && from == Page::Player && app.favReturnValid) {
    const int n = static_cast<int>(app.favCards.size());
    app.favFocus = clampInt(app.favReturnFocus, 0, std::max(0, n - 1));
    app.favScroll = app.favReturnScroll;
    app.zone = Zone::Grid;
    app.favReturnValid = false;
  }
  if (p == Page::Search && from == Page::Player && app.searchReturnValid) {
    const int n = static_cast<int>(app.results.size());
    app.searchResultFocus = clampInt(app.searchReturnFocus, 0, std::max(0, n - 1));
    app.searchResultScroll = app.searchReturnScroll;
    app.zone = Zone::SearchResults;
    app.searchReturnValid = false;
  }
  if (p == Page::Player) app.playerFocus = 2;
  app.showKeyboard = false;
  app.showQuality = false;
  app.bodyScroll = 0;
  if (p == Page::Home) loadHome(app, app.homeTab);
  if (p == Page::History) loadHistory(app);
  if (p == Page::Favorites) loadFavorites(app);
  app.dirty = true;
}

void openPlayer(App& app, const Card& card) {
  fq::logInfo("openPlayer bvid=%s title=%s", card.bvid.c_str(), card.title.c_str());
  if (card.live) {
    if (app.page == Page::Live) stopLive(app);
    app.liveReturn = app.page;
    app.liveReturnTab = app.homeTab;
    app.liveReturnFocus = app.gridFocus;
    app.liveReturnScroll = app.gridScroll;
    app.cur = card;
    app.page = Page::Live;
    app.liveInfo = LiveStream{};
    app.liveMsgs.clear(); app.liveLines.clear(); app.liveLinesDirty = true; app.liveRenderedCount = 0; app.liveLastPaint = 0;
    app.liveScroll = 0;
    app.liveError = false;
    app.liveLoaded = false;
    app.liveErr.clear();
    app.vidErr.clear();
    app.playing = false;
    app.zone = Zone::Grid;
    startLive(app, card);
    return;
  }
  if (app.page != Page::Player) app.playerReturn = app.page;
  if (app.page == Page::Dynamic) {
    app.dynReturnValid = true;
    app.dynReturnFocus = app.dynFocus;
    app.dynReturnScroll = app.dynScroll;
    app.dynReturnImage = app.dynImage;
  }
  if (app.page == Page::Home) {
    app.homeReturnValid = true;
    app.homeReturnTab = app.homeTab;
    app.homeReturnFocus = app.gridFocus;
    app.homeReturnScroll = app.gridScroll;
  }
  if (app.page == Page::History) {
    app.histReturnValid = true;
    app.histReturnFocus = app.histFocus;
    app.histReturnScroll = app.histScroll;
  }
  if (app.page == Page::Favorites) {
    app.favReturnValid = true;
    app.favReturnFocus = app.favFocus;
    app.favReturnScroll = app.favScroll;
  }
  if (app.page == Page::Search && app.searchDone) {
    app.searchReturnValid = true;
    app.searchReturnFocus = app.searchResultFocus;
    app.searchReturnScroll = app.searchResultScroll;
  }
  if (app.page == Page::Player) reportHistoryNow(app, true);
  app.cur = card;
  app.page = Page::Player;
  // 每个新视频先回到外部默认清晰度；源不支持时在 playurl 返回后再回退并高亮
  app.quality = app.defaultQuality;
  app.qualityFallback = -1;
  app.playInfo = PlayInfo{};
  app.pseudoCoin = false;
  app.tripleActive = false;
  app.tripleDone = false;
  for (auto& r : app.aboutRects) r = SDL_Rect{};
  setSystemVolume(app.volume);
  app.zone = Zone::PlayerTransport;
  app.playerFocus = 2;
  app.rightTab = 0;
  app.rightCursor = 0;
  app.rightScroll = 0;
  app.aboutScroll = 0;
  app.playerSettingRow = 0;
  app.lastStickAt = 0;
  app.tabCommentsLoading = app.tabCommentsLoaded = false;
  app.tabRelatedLoading = app.tabRelatedLoaded = false;
  app.pos = 0;
  app.dur = card.durationSec > 0 ? card.durationSec : 1122;
  app.playing = true;
  app.bodyScroll = 0;
  app.commentPage = 1;
  app.commentHasMore = false;
  app.commentLoadingMore = false;
  app.danmakuClock = 0;
  app.detail = Detail{};
  stopPlayback(app);
  app.pos = 0;
  app.vidErr.clear();
  loadDetail(app, card);
  app.dirty = true;
}

void runSearch(App& app) {
  app.searchDone = true;
  app.searchResultFocus = 0;
  app.searchResultScroll = 0;
  app.zone = Zone::SearchResults;
  app.page = Page::Search;
  loadSearch(app);
  app.dirty = true;
}

void ensureMeta(App& app, const std::string& bvid, const std::string& hint) {
  if (bvid.empty()) return;
  if (!hint.empty()) app.metaHint[bvid] = hint;
  auto it = app.meta.find(bvid);
  if (it != app.meta.end()) {
    if (it->second.loading || it->second.ok || app.now < it->second.retryAt) return;
  }
  if (app.metaQueued.count(bvid)) return;
  app.metaQueued.insert(bvid);
  app.metaQueue.push_back(bvid);
}

void pumpMeta(App& app) {
  while (app.metaInFlight < 3 && !app.metaQueue.empty()) {
    std::string bvid = app.metaQueue.front();
    app.metaQueue.pop_front();
    app.metaQueued.erase(bvid);
    app.meta[bvid].loading = true;
    app.meta[bvid].startedAt = app.now;
    ++app.metaInFlight;
    bili::Auth auth = app.auth;
    std::string hint = app.metaHint.count(bvid) ? app.metaHint[bvid] : "";
    app.metaTasks.post([&app, bvid, auth, hint] {
      bili::CardMeta cm;
      std::string err;
      double t0 = fq::nowSeconds();
      bool ok = false;
      if (!hint.empty()) {
        cm.desc = hint;
        ok = bili::videoTags(auth, bvid, cm.tags, &err);
        if (!ok) { err.clear(); ok = true; }  // 有 feed 简介就算成功，标签失败只是没有标签
      } else {
        ok = bili::fetchCardMeta(auth, bvid, cm, &err);
      }
      if (!ok) fq::logWarn("meta fail %s %.2fs %s", bvid.c_str(), fq::nowSeconds() - t0, err.c_str());
      app.metaTasks.postMain([&app, bvid, ok, cm, err] {
        --app.metaInFlight;
        auto& st = app.meta[bvid];
        st.loading = false;
        st.ok = ok;
        st.data = cm;
        st.err = err;
        if (ok) st.retryAt = 0;
        else st.retryAt = app.now + 30.0;
        app.dirty = true;
        pumpMeta(app);
      });
    });
  }
}

// 3+9+3 窗口：焦点行上下各一行，共 15 条；同时预取相邻 tab 的首屏 9 条
void ensureWindow(App& app) {
  const std::vector<Card>* list = nullptr;
  int key = -1;
  int focus = 0;
  if (app.page == Page::Home) {
    list = &app.homeCards[app.homeTab];
    key = app.homeTab;
    focus = app.gridFocus;
  } else if (app.page == Page::Search) {
    list = &app.results;
    key = 10;
    focus = app.searchResultFocus;
  } else if (app.page == Page::History) {
    list = &app.historyCards;
    key = 11;
    focus = app.histFocus;
  } else if (app.page == Page::Favorites) {
    list = &app.favCards;
    key = 12;
    focus = app.favFocus;
  } else if (app.page == Page::Settings) {
    // 设置页上屏跟随当前首页 tab；补一次窗预取，避免“简介加载中…”常驻
    list = &app.homeCards[app.homeTab];
    key = 20 + app.homeTab;
    focus = app.gridFocus;
  }
  if (!list || list->empty()) return;
  const int n = static_cast<int>(list->size());
  focus = clampInt(focus, 0, n - 1);
  const std::string focusBvid = (*list)[focus].bvid;
  if (app.windowTab == key && app.windowFocus == focus && app.windowSize == n &&
      app.windowFocusBvid == focusBvid)
    return;
  app.windowTab = key;
  app.windowFocus = focus;
  app.windowSize = n;
  app.windowFocusBvid = focusBvid;
  app.metaKeep.clear();

  auto touch = [&](const Card& c, bool big) {
    if (c.bvid.empty()) return;
    app.metaKeep.insert(c.bvid);
    ensureImageDownload(app, c.cover, 480, 270);
    ensureImageDownload(app, c.face, 160, 160);
    ensureMeta(app, c.bvid, c.desc);
    if (big) ensureImageDownload(app, c.cover, 1280, 720);
  };

  // 焦点卡最优先，避免 15 条排队时当前这条反而最后才到
  touch((*list)[focus], true);

  const int row = focus / 3;
  for (int r = row - 1; r <= row + 3; ++r) {
    for (int col = 0; col < 3; ++col) {
      int idx = r * 3 + col;
      if (idx < 0 || idx >= n || idx == focus) continue;
      touch((*list)[idx], std::abs(idx - focus) <= 6);
    }
  }

  if (app.page == Page::Home) {
    for (int t : {app.homeTab - 1, app.homeTab + 1}) {
      if (t < 0 || t > 5) continue;
      const auto& adj = app.homeCards[t];
      for (int i = 0; i < static_cast<int>(adj.size()) && i < 9; ++i) {
        touch(adj[i], false);
      }
    }
  }

  // 只保留新窗口需要的排队项，并把焦点卡提到队首（旧窗口的排队直接丢掉）
  {
    std::deque<std::string> keepQueue;
    for (const std::string& b : app.metaQueue) {
      if (app.metaKeep.count(b)) keepQueue.push_back(b);
    }
    app.metaQueue.swap(keepQueue);
    app.metaQueued.clear();
    for (const std::string& b : app.metaQueue) app.metaQueued.insert(b);
    auto fit = std::find(app.metaQueue.begin(), app.metaQueue.end(), focusBvid);
    if (fit != app.metaQueue.end()) {
      app.metaQueue.erase(fit);
      app.metaQueue.push_front(focusBvid);
    }
  }

  // 控制元数据缓存规模：保留当前窗口/相邻页，清掉更早的预留
  if (app.meta.size() > 48) {
    for (auto it = app.meta.begin(); it != app.meta.end();) {
      if (!it->second.loading && !app.metaKeep.count(it->first)) it = app.meta.erase(it);
      else ++it;
      if (app.meta.size() <= 40) break;
    }
  }
  pumpMeta(app);
}

// 系统 CPU 占用（/proc/stat 差值）与可用内存（/proc/meminfo）
double readCpuPercent() {
  FILE* f = fopen("/proc/stat", "r");
  if (!f) return 0;
  char tag[16];
  long long u = 0, n = 0, sy = 0, idle = 0, iow = 0, irq = 0, sirq = 0, steal = 0;
  int got = fscanf(f, "%15s %lld %lld %lld %lld %lld %lld %lld %lld", tag, &u, &n, &sy,
                   &idle, &iow, &irq, &sirq, &steal);
  fclose(f);
  if (got < 5) return 0;
  long long total = u + n + sy + idle + iow + irq + sirq + steal;
  long long idleAll = idle + iow;
  static long long lastTotal = 0, lastIdle = 0;
  double pct = 0;
  if (lastTotal > 0 && total > lastTotal) {
    double dt = static_cast<double>(total - lastTotal);
    double di = static_cast<double>(idleAll - lastIdle);
    pct = 100.0 * (1.0 - di / dt);
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
  }
  lastTotal = total;
  lastIdle = idleAll;
  return pct;
}

long readMemAvailableMB() {
  FILE* f = fopen("/proc/meminfo", "r");
  if (!f) return 0;
  char line[256];
  long kb = 0;
  while (fgets(line, sizeof(line), f)) {
    if (strncmp(line, "MemAvailable:", 13) == 0) {
      kb = atol(line + 13);
      break;
    }
  }
  fclose(f);
  return kb / 1024;
}

void tick(App& app, double dt) {
  if (app.page == Page::Live) tickLive(app);
  if (getenv("BILIRGDS_GLES_DEMO_SCROLL") && app.page == Page::Home &&
      app.glesCardsLayer.valid()) {
    int maxScroll = std::max(0, app.glesCardsLayer.h - (BOTTOM - HOME_TOP));
    app.gridScroll = maxScroll > 0 ? (app.gridScroll + 12) % (maxScroll + 1) : 0;
    app.dirty = true;
  }
  if (getenv("BILIRGDS_GLES_DEMO_TOAST") && app.page == Page::Home) {
    static double nextToast = 0;
    if (app.now >= nextToast) {
      app.notify("GPU 合成提示测试", 1.2);
      nextToast = app.now + 2.0;
    }
  }
  if (getenv("BILIRGDS_GLES_DEMO_COMMENT") && app.page == Page::Player &&
      app.rightTab == RT_COMMENTS && app.glesCardsLayer.valid()) {
    int viewH = 684 - 82 - 52;
    int maxScroll = std::max(0, app.glesCardsLayer.h - viewH);
    app.bodyScroll = maxScroll > 0 ? (app.bodyScroll + 8) % (maxScroll + 1) : 0;
    app.dirty = true;
  }
  // Player right-list inertia (parts/related).
  if (app.touchScrollFling && !app.touchDragActive && app.page == Page::Player &&
      (app.touchListKind == 7 || app.touchListKind == 8)) {
    int maxScroll = playerRightMaxScroll(app);
    int before = app.rightScroll;
    app.rightScroll = clampInt(app.rightScroll + (int)std::lround(app.touchScrollVel * dt),
                               0, maxScroll);
    app.touchScrollVel *= std::exp(-5.0 * dt);
    if (app.rightScroll != before) app.dirty = true;
    if (app.rightScroll <= 0 || app.rightScroll >= maxScroll ||
        std::abs(app.touchScrollVel) < 40.0) {
      app.touchScrollVel = 0;
      app.touchScrollFling = false;
    }
  } else if (app.touchScrollFling && !app.touchDragActive && app.page == Page::Dynamic &&
      (app.touchListKind == 5 || app.touchListKind == 6)) {
    int* scroll = app.touchListKind == 5 ? &app.dynScroll : &app.dynCommentScroll;
    int maxScroll = app.touchListKind == 5 ? dynFeedMaxScroll(app) : dynCommentMaxScroll(app);
    int before = *scroll;
    *scroll = clampInt(*scroll + (int)std::lround(app.touchScrollVel * dt), 0, maxScroll);
    app.touchScrollVel *= std::exp(-5.0 * dt);
    if (*scroll != before) app.dirty = true;
    if (*scroll <= 0 || *scroll >= maxScroll || std::abs(app.touchScrollVel) < 40.0) {
      app.touchScrollVel = 0;
      app.touchScrollFling = false;
    }
  } else if (app.touchScrollFling && !app.touchDragActive) {
    TouchList list;
    if (!touchListFor(app, app.touchListKind, list)) {
      app.touchScrollFling = false;
      app.touchScrollVel = 0;
    } else {
      int maxScroll = touchMaxScroll(list);
      int before = *list.scroll;
      *list.scroll = clampInt(*list.scroll + static_cast<int>(std::lround(app.touchScrollVel * dt)),
                              0, maxScroll);
      app.touchScrollVel *= std::exp(-5.0 * dt);
      if (*list.scroll != before) app.dirty = true;
      if (*list.scroll >= maxScroll - 140) touchLoadMore(app, list.kind);
      if (*list.scroll <= 0 || *list.scroll >= maxScroll ||
          std::abs(app.touchScrollVel) < 40.0) {
        app.touchScrollVel = 0;
        app.touchScrollFling = false;
      }
    }
  } else if (!app.touchDragActive) {
    app.touchScrollFling = false;
    app.touchScrollVel = 0;
  }
  // Comment-panel inertia.
  if (app.page == Page::Player && app.rightTab == RT_COMMENTS &&
      app.commentTouchFling && !app.commentTouchActive) {
    int maxScroll = commentsMaxScroll(app);
    int before = app.bodyScroll;
    app.bodyScroll = clampInt(app.bodyScroll + static_cast<int>(std::lround(app.commentTouchVel * dt)),
                              0, maxScroll);
    app.commentTouchVel *= std::exp(-5.0 * dt);
    if (app.bodyScroll != before) app.dirty = true;
    if (app.bodyScroll >= maxScroll - 80) loadMoreComments(app);
    if (app.bodyScroll <= 0 || app.bodyScroll >= maxScroll ||
        std::abs(app.commentTouchVel) < 40.0) {
      app.commentTouchVel = 0;
      app.commentTouchFling = false;
    }
  } else if (app.page != Page::Player || app.rightTab != RT_COMMENTS) {
    app.commentTouchFling = false;
    app.commentTouchVel = 0;
  }
  // 触摸松开事件若丢帧，三连动画不能一直挂着；0.35s 没有触摸状态就取消。
  if (app.tripleActive && app.now - app.tripleLastSeen > 0.35) {
    app.tripleActive = false;
    app.tripleDone = false;
    app.dirty = true;
  }
  // 动态焦点停下 0.35s 后再发评论请求；快速上下翻动时只更新右栏占位。
  if (app.page == Page::Dynamic && app.dynCommentPending && app.now >= app.dynCommentDue) {
    app.dynCommentPending = false;
    if (!app.dyns.empty()) {
      app.dynFocus = clampInt(app.dynFocus, 0, (int)app.dyns.size() - 1);
      const Dynamic& dy = app.dyns[app.dynFocus];
      if (dy.commentOid == app.dynCommentOid) loadDynComments(app, false);
    }
  }
  if (app.debugExpandComment >= 0 && app.tabCommentsLoaded && !app.detail.comments.empty()) {
    int i = app.debugExpandComment;
    app.debugExpandComment = -1;
    app.commentCursor = std::max(0, std::min(i, (int)app.detail.comments.size() - 1));
    app.rightTab = 1;
    toggleCommentReplies(app, app.commentCursor);
  }
  ensureWindow(app);
  pumpMeta(app);

  // Physical volume keys are handled by bananad. Follow its level so the on-screen
  // volume bar stays in sync (the old code only read the stock Master control).
  {
    static double lastVolPoll = 0;
    if (app.now - lastVolPoll > 0.5) {
      lastVolPoll = app.now;
      int v = systemVolume();
      if (v >= 0 && v != app.volume) {
        app.volume = v;
        app.dirty = true;
      }
    }
  }

  // 番剧/影视聚焦预览：按 season 拉 evaluate，缓存起来，切焦点立即换文案。
  {
    Card hero = heroOf(app);
    if (hero.pgc && hero.seasonId > 0) {
      const long long sid = hero.seasonId;
      const std::string target = "pgc:" + std::to_string(sid);
      if (app.previewTarget != target) {
        app.previewTarget = target;
        auto it = app.pgcDescCache.find(sid);
        app.previewDesc = it == app.pgcDescCache.end() ? std::string() : it->second;
        app.previewAt = app.now;
        app.previewFetching = false;
        app.previewErr.clear();
        app.dirty = true;
      }
      if (app.previewDesc.empty() && !app.previewFetching &&
          app.now - app.previewAt > 0.30) {
        app.previewFetching = true;
        bili::Auth auth = app.auth;
        app.previewTasks.post([&app, sid, auth, target] {
          std::string d, e;
          bool ok = fetchPgcDesc(auth, sid, d, e);
          app.previewTasks.postMain([&app, sid, ok, d, e, target] {
            app.previewFetching = false;
            std::string text = (ok && !d.empty()) ? d : "暂无简介";
            app.pgcDescCache[sid] = text;
            if (app.previewTarget == target) {
              app.previewDesc = text;
              app.dirty = true;
            }
          });
        });
      }
    }
  }

  // 首屏加载完后并行预热其他 tab：L1/R1 切过去直接有数据，不用等网络
  if (app.page == Page::Home && app.homeLoaded[app.homeTab] && !app.tabsWarmed) {
    app.tabsWarmed = true;
    for (int i = 0; i < 6; ++i) {
      if (i == app.homeTab || app.homeLoaded[i] || app.homeLoading[i] || app.homeError[i]) continue;
      loadHome(app, i);
    }
  }

  // 焦点接近列表末尾时自动续页，按键到底就能直接看到下一页（--focus 调试也生效）
  if (app.page == Page::Home && !app.homeCards[app.homeTab].empty() &&
      app.gridFocus + 4 >= static_cast<int>(app.homeCards[app.homeTab].size())) {
    loadMoreHome(app);
  } else if (app.page == Page::History && !app.historyCards.empty() &&
             app.histFocus + 4 >= static_cast<int>(app.historyCards.size())) {
    loadMoreHistory(app);
  } else if (app.page == Page::Favorites && !app.favCards.empty() &&
             app.favFocus + 4 >= static_cast<int>(app.favCards.size())) {
    loadMoreFavorites(app);
  } else if (app.page == Page::Search && !app.results.empty() &&
             app.searchResultFocus + 4 >= static_cast<int>(app.results.size())) {
    loadMoreSearch(app);
  }

  // 焦点切换时提前把当前/邻位卡片的高清封面和头像排进队列，切过去时已经在缓存里
  if (app.page == Page::Home) {
    const std::vector<Card>& cards = cardsFor(app, app.homeTab);
    int f = clampInt(app.gridFocus, 0, std::max(0, (int)cards.size() - 1));
    if (app.prefetchTab != app.homeTab || app.prefetchFocus != f) {
      app.prefetchTab = app.homeTab;
      app.prefetchFocus = f;
      static const int kOffsets[] = {0, 1, -1, 2, -2, 3, -3};
      for (int off : kOffsets) {
        int i = f + off;
        if (i < 0 || i >= (int)cards.size()) continue;
        ensureImageDownload(app, cards[i].cover, 1280, 720);
        ensureImageDownload(app, cards[i].face, 160, 160);
      }
    }
  }
  if (app.vid.active()) {
    app.vid.poll();
    // 上屏右上角：FPS / CPU / 剩余内存（mpv osd-overlay，每秒刷新）
    if (app.showStats && app.now - app.statAt >= 1.0) {
      app.statAt = app.now;
      app.statCpu = readCpuPercent();
      app.statMemMB = readMemAvailableMB();
      double fps = app.vid.fps > 0.5 ? app.vid.fps : app.playInfo.fps;
      char st[512];
      snprintf(st, sizeof(st),
               "FPS %.0f  CPU %.0f%%  MEM %ldM\nCACHE %.1fM/s (%.0fs)  BIT %.1fM  DROP %lld",
               fps, app.statCpu, app.statMemMB,
               app.vid.cacheSpeed / 1048576.0, app.vid.cacheDur, sourceBitrate(app) / 1000000.0, app.vid.drops);
      app.vid.showText(st);
    }
    if (app.vid.dur > 0) app.dur = app.vid.dur;
    if (app.vid.pos >= 0) app.pos = app.vid.pos;
    if (!app.vid.ended) app.playing = !app.vid.paused;
  }
  // mpv 已退出但 eof 事件已收到（或被 waitpid 回收时补上）：统一做一次收尾。
  if (app.vid.ended) {
    if (app.vid.dur > 0) app.dur = app.vid.dur;
    app.pos = app.dur;
    app.playing = false;
    if (!app.endNotified) {
      app.endNotified = true;
      app.dirty = true;
      app.vid.stop();
      dropDanmakuFile(app);
    }
  }
  if (app.playing && !app.vid.active()) {
    app.pos += dt;
    app.danmakuClock += dt;
    if (app.pos >= app.dur) {
      app.pos = app.dur;
      app.playing = false;
    }
  }
  // 详情/播放地址还在路上时保持重绘，否则 loading 圈只转半圈就停住。
  if (app.page == Page::Player && (app.detail.loading || app.playLoading)) app.dirty = true;
  if (app.toastOn()) app.dirty = true;
  pollLogin(app);
}


void stopLive(App& app) {
  app.liveChat.stop();
  app.vid.stop();
  app.liveVideoStarted = false;
  app.playing = false;
  app.liveLoaded = false;
  app.liveLoading = false;
  ++app.liveGen;
  app.dirty = true;
}

void startLive(App& app, const Card& card) {
  const int gen = ++app.liveGen;
  app.liveLoading = true;
  app.liveLoaded = false;
  app.liveError = false;
  app.liveErr.clear();
  app.liveMsgs.clear();
  app.liveVideoStarted = false;
  auto auth = app.auth;
  const long long rid = card.roomId;
  const std::string uname = card.up;
  const int qn = app.liveQn;
  app.tasks.post([&app, gen, auth, rid, uname, qn] {
    LiveStream st;
    std::string e;
    bool ok = fetchLiveStream(auth, rid, uname, st, e, qn);
    app.tasks.postMain([&app, gen, ok, st, e, auth, rid] {
      if (gen != app.liveGen || app.page != Page::Live) return;
      app.liveLoading = false;
      if (!ok) {
        app.liveError = true;
        app.liveErr = e;
        app.notify(e, 3);
        app.dirty = true;
        return;
      }
      LiveStream ls = st;
      if (app.forceLivePortrait) { ls.portrait = true; ls.hwdec = false; }
      app.liveInfo = ls;
      app.liveLoaded = true;
      app.liveError = false;
      app.cur.cover = ls.cover.empty() ? app.cur.cover : ls.cover;
      app.cur.up = ls.uname.empty() ? app.cur.up : ls.uname;
      std::string ve;
      const int rot = ls.portrait ? 90 : 0;
      if (!headlessVideo()) {
        if (!app.vid.start(app.paths, ls.url, "", ls.hwdec, 0, "", &ve, false, rot, true, true)) {
          app.liveError = true;
          app.liveErr = ve;
          app.dirty = true;
          return;
        }
        app.liveVideoStarted = true;
        app.playing = false;  // 直播页只在弹幕/状态变化时重绘，避免和 mpv 抢 CPU
      }
      std::string ce;
      app.liveChat.start(rid, auth, &ce);
      app.dirty = true;
    });
  });
  app.dirty = true;
}

static void reloadLiveVideo(App& app) {
  if (!app.liveLoaded) return;
  const long long rid = app.liveInfo.roomId;
  const std::string uname = app.liveInfo.uname;
  const int qn = app.liveQn;
  auto auth = app.auth;
  const int gen = ++app.liveGen;
  app.vid.stop();
  app.liveVideoStarted = false;
  app.playing = false;
  app.liveError = false;
  app.tasks.post([&app, gen, auth, rid, uname, qn] {
    LiveStream st;
    std::string e;
    bool ok = fetchLiveStream(auth, rid, uname, st, e, qn);
    app.tasks.postMain([&app, gen, ok, st, e] {
      if (gen != app.liveGen || app.page != Page::Live) return;
      if (!ok) { app.liveErr = e; app.liveError = true; app.dirty = true; return; }
      app.liveInfo = st;
      app.cur.cover = st.cover.empty() ? app.cur.cover : st.cover;
      app.cur.up = st.uname.empty() ? app.cur.up : st.uname;
      if (!headlessVideo()) {
        std::string ve;
        const int rot = st.portrait ? 90 : 0;
        if (!app.vid.start(app.paths, st.url, "", st.hwdec, 0, "", &ve, false, rot, true, true)) {
          app.liveErr = ve; app.liveError = true; app.dirty = true; return;
        }
        app.liveVideoStarted = true;
        app.playing = false;  // 直播页只在弹幕/状态变化时重绘，避免和 mpv 抢 CPU
      }
      app.dirty = true;
    });
  });
}

void tickLive(App& app) {
  std::vector<LiveMsg> add;
  app.liveChat.drain(add);
  if (!add.empty()) {
    for (auto& m : add) {
      app.liveMsgs.push_back(std::move(m));
    }
    if (app.liveMsgs.size() > 300)
      app.liveMsgs.erase(app.liveMsgs.begin(), app.liveMsgs.begin() + (app.liveMsgs.size() - 300));
    const double now = fq::nowSeconds();
    const size_t fresh = app.liveMsgs.size() - app.liveRenderedCount;
    // 攒够 10 条再重绘；首条/低峰期最多 0.7s 也强制刷一次，避免一直不显示。
    if (fresh >= 20 || app.liveLines.empty() || now - app.liveLastPaint > 3.0) {
      app.liveLinesDirty = true;
      app.liveRenderedCount = app.liveMsgs.size();
      app.liveLastPaint = now;
      app.dirty = true;
    }
  }
  app.vid.poll();
  if (app.liveVideoStarted && !app.vid.active() && !app.vidErr.empty()) {
    app.liveErr = "直播流已断开：" + app.vidErr;
    app.liveError = true;
    app.liveVideoStarted = false;
    app.playing = false;
    app.dirty = true;
  }
  // 直播画面持续在动，但下屏评论只需要在收到新弹幕时重绘
}

void drawLiveBottom(App& app) {
  Canvas& c = app.canvas;
  const bool portrait = app.liveInfo.portrait;
  const int W = portrait ? 768 : 1024;
  const int H = portrait ? 1024 : 768;
  c.clearClip();
  c.beginCache(W, H);
  c.rect(SDL_Rect{0, 0, W, H}, theme::BG);
  c.rect(SDL_Rect{0, 0, 4, H}, theme::ACCENT);
  c.rect(SDL_Rect{0, 0, W, 96}, theme::SURFACE);
  c.roundRect(SDL_Rect{18, 20, 68, 28}, 8, theme::ACCENT);
  c.textCenter("LIVE", 52, 24, theme::TEXT, 15);
  c.textEllipsis(app.liveInfo.title.empty() ? app.cur.title : app.liveInfo.title,
                 100, 18, W - 124, theme::TEXT, 23);
  std::string sub = (app.liveInfo.uname.empty() ? app.cur.up : app.liveInfo.uname);
  if (app.liveInfo.online > 0) sub += "  ·  " + fmtCount(app.liveInfo.online) + " 人气";
  if (app.liveInfo.portrait) sub += "  ·  竖屏";
  c.textEllipsis(sub, 100, 58, W - 124, theme::TEXT_FAINT, 16);

  const int top = 108, footer = 34;
  const int viewH = H - top - footer;
  if (app.liveLoading) {
    c.textCenter("正在连接直播…", W / 2, top + viewH / 2 - 14, theme::TEXT_DIM, 20);
  } else if (app.liveError && app.liveMsgs.empty()) {
    c.textCenter(app.liveErr.empty() ? "直播加载失败" : app.liveErr, W / 2,
                 top + viewH / 2 - 30, theme::TEXT_DIM, 19);
    c.textCenter("按 B 返回", W / 2, top + viewH / 2 + 6, theme::TEXT_FAINT, 16);
  } else if (app.liveMsgs.empty()) {
    c.textCenter("等待弹幕…", W / 2, top + viewH / 2 - 12, theme::TEXT_DIM, 19);
    c.textCenter(app.liveChat.status, W / 2, top + viewH / 2 + 20, theme::TEXT_FAINT, 15);
  } else {
    if (app.liveLinesDirty) {
      app.liveLines.clear();
      std::vector<App::LiveLine> rev;
      const int colW = (W - 60) / 2;
      for (auto it = app.liveMsgs.rbegin(); it != app.liveMsgs.rend(); ++it) {
        auto ls = c.wrap(it->user + "  " + it->text, colW, 17);
        for (size_t k = 0; k < ls.size(); ++k) {
          App::LiveLine ll;
          if (k == 0 && ls[k].rfind(it->user + "  ", 0) == 0) {
            ll.user = it->user;
            ll.text = ls[k].substr(it->user.size() + 2);
          } else {
            ll.text = std::move(ls[k]);
          }
          rev.push_back(std::move(ll));
        }
        if (rev.size() >= 60) break;
      }
      std::reverse(rev.begin(), rev.end());
      if (rev.size() > 40) rev.erase(rev.begin(), rev.end() - 40);
      app.liveLines = std::move(rev);
      app.liveLinesDirty = false;
    }
    const int colW = (W - 60) / 2;
    for (int i = 0; i < (int)app.liveLines.size() && i < 40; ++i) {
      const int col = i / 20, row = i % 20;
      const int x = 22 + col * (colW + 16);
      const int y = top + row * 26;
      const auto& ll = app.liveLines[i];
      if (!ll.user.empty()) {
        c.text(ll.user, x, y, theme::ACCENT, 17);
        const int uw = c.measure(ll.user + "  ", 17);
        c.textEllipsis(ll.text, x + uw, y, colW - uw, theme::TEXT, 17);
      } else {
        c.textEllipsis(ll.text, x, y, colW, theme::TEXT, 17);
      }
    }
    c.setClip(SDL_Rect{0, top, W, viewH});
    c.clearClip();
  }
  if (app.liveShowQuality) {
    c.rect(SDL_Rect{0, 0, W, H}, SDL_Color{0, 0, 0, 150});
    const int pw = 340, ph = 260;
    const int px = (W - pw) / 2, py = (H - ph) / 2;
    c.roundRect(SDL_Rect{px, py, pw, ph}, 16, theme::SURFACE2);
    c.roundRectOutline(SDL_Rect{px, py, pw, ph}, 16, 1, theme::ACCENT);
    c.textCenter("直播清晰度", W / 2, py + 16, theme::TEXT, 20);
    static const char* names[4] = {"原画（1080P+）", "蓝光（1080P）", "超清（720P）", "流畅（480P）"};
    for (int i = 0; i < 4; ++i) {
      SDL_Rect r{px + 24, py + 54 + i * 42, pw - 48, 34};
      bool on = i == app.liveQualityFocus;
      c.roundRect(r, 8, on ? theme::ACCENT : theme::SURFACE3);
      c.textCenter(names[i], W / 2, r.y + 7, on ? theme::TEXT : theme::TEXT_DIM, 17);
    }
    c.textCenter("A 应用 · B 关闭", W / 2, py + ph - 26, theme::TEXT_FAINT, 13);
  }
  if (app.vid.active() && app.showStats) {
    char sbuf[160];
    snprintf(sbuf, sizeof(sbuf), "FPS %.0f · CACHE %.1fM/s (%.0fs) · BIT %.1fM · DROP %lld",
             app.vid.fps > 0.5 ? app.vid.fps : app.playInfo.fps,
             app.vid.cacheSpeed / 1048576.0, app.vid.cacheDur, sourceBitrate(app) / 1000000.0, app.vid.drops);
    c.textEllipsis(sbuf, 16, H - 52, W - 32, theme::TEXT_DIM, 12);
  }
  c.textCenter("Y 清晰度  ·  B 返回  ·  " + app.liveChat.status, W / 2, H - 28,
               theme::TEXT_FAINT, 14);
  c.endCache();
  if (portrait) c.drawCacheRotated(512, PANEL + 384, 90);
  else c.drawCache(0, PANEL);
}

void handleLive(App& app, InputState& in) {
  if (app.liveShowQuality) {
    if (tap(in, Btn::B)) { app.liveShowQuality = false; app.dirty = true; return; }
    if (tap(in, Btn::Up)) { app.liveQualityFocus = (app.liveQualityFocus + 3) % 4; app.dirty = true; return; }
    if (tap(in, Btn::Down)) { app.liveQualityFocus = (app.liveQualityFocus + 1) % 4; app.dirty = true; return; }
    if (tap(in, Btn::A)) {
      static const int qs[4] = {10000, 400, 250, 150};
      app.liveQn = qs[app.liveQualityFocus];
      app.liveShowQuality = false;
      reloadLiveVideo(app);
      app.dirty = true;
      return;
    }
    return;
  }
  if (tap(in, Btn::Y)) {
    app.liveShowQuality = true;
    app.liveQualityFocus = app.liveQn == 10000 ? 0 : app.liveQn == 400 ? 1 : app.liveQn == 250 ? 2 : 3;
    app.dirty = true;
    return;
  }
  if (tap(in, Btn::B)) {
    stopLive(app);
    go(app, Page::Home);
    app.homeTab = app.liveReturnTab;
    app.gridFocus = app.liveReturnFocus;
    app.gridScroll = app.liveReturnScroll;
    app.zone = Zone::Grid;
    ensureGridVisible(app, app.gridFocus, app.gridScroll, HOME_TOP);
    app.dirty = true;
    return;
  }
  if (tap(in, Btn::A)) {
    // 直播没有播放/暂停，A 暂不处理，避免误触
    return;
  }
}

void handleInput(App& app, InputState& in) {
  // 退出：菜单键/电源键（与 bili_music 的约定一致）
  if (tap(in, Btn::Quit) || tap(in, Btn::Power)) {
    app.quit = true;
    return;
  }
  // 机身侧键：直接调系统音量，播放中的声音跟着 sink 变化
  {
    bool up = tap(in, Btn::VolUp);
    bool down = tap(in, Btn::VolDown);
    if (up || down) {
      int target = app.volume + (up ? 5 : -5);
      target = std::clamp(target, 0, 100);
      int got = setSystemVolume(target);
      app.volume = got >= 0 ? got : target;
      saveVolumePref(app.paths.data + "/volume.ini", app.volume);
      if (got < 0 && app.vid.active()) app.vid.setVolume(app.volume);
      app.notify("系统音量 " + std::to_string(app.volume) + "%");
      app.dirty = true;
      return;
    }
  }
  if (app.showAbout) {
    if (tap(in, Btn::B)) app.showAbout = false;
    else if (tap(in, Btn::A)) toggleAuthorFollow(app, 0);
    else if (tap(in, Btn::Left) || tap(in, Btn::Right)) { /* 单按钮，无切换 */ }
    app.dirty = true;
    return;
  }
  if (app.showLogin) {
    if (tap(in, Btn::B)) {
      app.showLogin = false;
      app.dirty = true;
    } else if (tap(in, Btn::A) && (app.loginState == 5 || app.loginState == 6)) {
      app.showLogin = false;
      startLogin(app);
    }
    return;
  }
  // 设置页 START：两次确认退出
  if (app.page == Page::Settings && tap(in, Btn::Start)) {
    requestQuit(app);
    return;
  }
  // 播放页音量条：按住拖动时连续生效（touchPressed 由单击路径处理）
  if (app.page == Page::Player && in.touchDown && !in.touchPressed &&
      in.touchY >= PANEL + 300 + 46 + 3 * 72 && in.touchY <= PANEL + 300 + 46 + 3 * 72 + 66 &&
      in.touchX >= 80 && in.touchX <= 464) {
    int target = std::clamp((in.touchX - 112) * 100 / 280, 0, 100);
    int got = setSystemVolume(target);
    app.volume = got >= 0 ? got : target;
    saveVolumePref(app.paths.data + "/volume.ini", app.volume);
    if (got < 0 && app.vid.active()) app.vid.setVolume(app.volume);
    app.dirty = true;
    return;
  }
  if (handleTouch(app, in)) {
    app.dirty = true;
    return;
  }
  if (app.showKeyboard) {
    handleKeyboard(app, in);
    return;
  }
  if (app.showQuality) {
    handleQuality(app, in);
    return;
  }
  if (app.page == Page::Live) handleLive(app, in);
  else if (app.page == Page::Player) handlePlayer(app, in);
  else if (app.page == Page::Dynamic) handleDynamic(app, in);
  else handleBrowse(app, in);
}

void render(App& app) {
  Canvas& c = app.canvas;
  const bool prof = getenv("BILIRGDS_PROFILE") != nullptr;
  double pt0 = fq::nowSeconds();
  c.fill(theme::BG);
  // 上屏已经被 mpv 视频占满时不再重复绘制预览，省掉一整块 1024×768 合成。
  // 续播（IPC seek）时 firstFrame 有时不会再次置位，但 mpv 已经在出画；
  // 只要播放器进程还活着且不在加载态，就让视频窗口接管上屏。
  // 注意：点播必须等 firstFrame 再隐藏上屏。mpv 从窗口起播、首帧到达前的窗口是纯黑，
  // 这时把应用表面藏掉，用户看到的就是一块黑屏（网络慢时能黑十几秒）。
  const bool videoOnTop =
      (app.page == Page::Live && app.liveVideoStarted) ||
      (app.page == Page::Player && !headlessVideo() && app.playing && !app.playLoading &&
       app.vid.active() && app.vid.firstFrame);
  {
    static int lastVot = -1;
    int vot = videoOnTop ? 1 : 0;
    if (vot != lastVot) {
      lastVot = vot;
      fq::logInfo("videoOnTop=%d page=%d playing=%d loading=%d active=%d headless=%d firstFrame=%d",
              vot, (int)app.page, app.playing ? 1 : 0, app.playLoading ? 1 : 0,
              app.vid.active() ? 1 : 0, headlessVideo() ? 1 : 0, app.vid.firstFrame ? 1 : 0);
    }
  }
  double pt1 = fq::nowSeconds();
  if (videoOnTop) {
    // 上屏这层 wl_shm 表面会保留最后一次预览帧；mpv 全屏窗口在它下面时，
    // 不隐藏就会一直看到封面/加载动画，误以为视频没出来。
    if (!app.topHidden) { app.plat.setTopVisible(false); app.topHidden = true; }
  } else {
    if (app.topHidden) { app.plat.setTopVisible(true); app.topHidden = false; }
    static std::string topKey;
    std::string key = std::to_string(static_cast<int>(app.page)) + "|" + nowClockString();
    if (app.page == Page::Settings) {
      key += "|s|" + app.me.name + "|" + app.me.face;
    } else {
      Card hc = heroOf(app);
      key += "|" + hc.bvid + "|" + hc.cover + "|" + hc.title + "|" + hc.up + "|" +
             hc.face + "|" + std::to_string(hc.play) + "|" + std::to_string(hc.danmaku) +
             "|" + hc.meta + "|" + hc.desc + "|" + hc.tname + "|" + std::to_string(app.quality);
      auto mi = app.meta.find(hc.bvid);
      if (mi != app.meta.end() && mi->second.ok) {
        key += "|" + mi->second.data.desc;
        for (const auto& tag : mi->second.data.tags) key += "|" + tag;
      }
      key += "|" + app.previewDesc;
      if (!hc.cover.empty() &&
          fileReadable(coverVariantPath(app.paths, hc.cover, 1280, 720))) key += "|R";
    }
    if (key != topKey || !c.cacheMatches(W, PANEL + APPBAR_H)) {
      c.beginCache(W, PANEL + APPBAR_H);
      drawTop(app);
      drawAppBar(app);
      c.endCache();
      if ((getenv("BILIRGDS_GLES_LAYERS") || getenv("BILIRGDS_GLES_COMPOSITE")) && c.cacheTexture()) {
        readTextureLayer(c, c.cacheTexture(), W, PANEL + APPBAR_H, app.glesTopLayer);
      }
      topKey = key;
    }
    c.drawCacheOpaque(0, 0);
  }
  double pt2 = fq::nowSeconds();

  if ((getenv("BILIRGDS_GLES_LAYERS") || getenv("BILIRGDS_GLES_COMPOSITE")) &&
      (app.page == Page::Home || app.page == Page::History || app.page == Page::Favorites ||
       (app.page == Page::Search && app.searchDone))) {
    static std::string chromeKey;
    std::string ck = std::to_string(static_cast<int>(app.page)) + "|" +
                     std::to_string(app.homeTab) + "|" + std::to_string(app.rail) + "|" +
                     std::to_string(static_cast<int>(app.zone)) + "|" + nowClockString();
    if (app.page == Page::Search) {
      ck += "|s" + std::to_string(app.searchTab) + "|" + app.query + "|" +
            std::to_string(static_cast<int>(searchCardsRef(app).size()));
    }
    if (ck != chromeKey) {
      drawRail(app);
      drawAppBar(app);
      if (app.page == Page::Home) drawHomeTabs(app);
      if (app.page == Page::Search) drawSearchChrome(app);
      drawBrowseModeBar(app);
      readCanvasLayer(c, SDL_Rect{0, PANEL, W, PANEL}, app.glesChromeLayer);
      chromeKey = ck;
    }
  }

  const bool glesFullPage = app.page == Page::Settings || app.page == Page::Profile;
  if (getenv("BILIRGDS_GLES_COMPOSITE") && glesFullPage) {
    static std::string fullKey;
    std::string fk = std::to_string(static_cast<int>(app.page)) + "|" +
                     std::to_string(app.inputSeq) + "|" + std::to_string(app.rail) + "|" +
                     std::to_string(static_cast<int>(app.zone)) + "|" +
                     std::to_string(app.settingsRow) + "|" + std::to_string(app.profileRow) +
                     "|" + nowClockString() + "|" + (app.me.logged ? "1" : "0") + "|" +
                     app.me.name + "|" + app.me.face + "|" + std::to_string(app.me.following) +
                     "|" + std::to_string(app.me.follower) + "|" +
                     std::to_string(app.me.likes) + "|" + std::to_string(app.defaultQuality) +
                     "|" + std::to_string(app.liveQn) + "|" + (app.showStats ? "1" : "0") +
                     "|" + (app.danmaku ? "1" : "0") + "|" + std::to_string(app.danmakuArea);
    if (fk != fullKey) {
      drawRail(app);
      drawAppBar(app);
      if (app.page == Page::Settings) drawSettings(app); else drawProfile(app);
      drawBrowseModeBar(app);
      readCanvasLayer(c, SDL_Rect{0, PANEL, W, PANEL}, app.glesChromeLayer);
      fullKey = fk;
    }
  }

  const bool glesPlayer = getenv("BILIRGDS_GLES_COMPOSITE") && app.page == Page::Player &&
                          app.rightTab == RT_COMMENTS && !app.detail.comments.empty() &&
                          !app.detail.loading && !app.tabCommentsLoading;
  if (glesPlayer) {
    static std::string playerChromeKey;
    std::string pk = std::to_string(app.inputSeq) + "|" + (app.playing ? "1" : "0") +
                     "|" + std::to_string(app.rightTab) + "|" + std::to_string((int)app.zone) +
                     "|" + std::to_string(app.playerSettingRow) + "|" +
                     std::to_string(app.quality) + "|" + std::to_string(app.volume) +
                     "|" + (app.showStats ? "1" : "0") + "|" + (app.danmaku ? "1" : "0") +
                     "|" + nowClockString();
    if (pk != playerChromeKey) {
      drawPlayer(app, true, true);
      readCanvasLayer(c, SDL_Rect{0, PANEL, W, PANEL}, app.glesChromeLayer);
      playerChromeKey = pk;
    }
    playerCommentLayerTexture(app);
    playerProgressLayerTexture(app);
  }

  if (getenv("BILIRGDS_GLES_COMPOSITE")) {
    GridWindow warm;
    if (app.page == Page::Home)
      gridStripTexture(app, gHomeStrip, "home", app.homeCards[app.homeTab],
                       app.zone == Zone::Grid ? app.gridFocus : -1, app.zone == Zone::Grid,
                       app.gridScroll, BOTTOM - HOME_TOP, warm);
    else if (app.page == Page::History)
      gridStripTexture(app, gFeedStrip, "history", app.historyCards, app.histFocus,
                       app.zone == Zone::Grid, app.histScroll, BOTTOM - HOME_TOP, warm);
    else if (app.page == Page::Favorites)
      gridStripTexture(app, gFeedStrip, "favorites", app.favCards, app.favFocus,
                       app.zone == Zone::Grid, app.favScroll, BOTTOM - HOME_TOP, warm);
    else if (app.page == Page::Search && app.searchDone)
      gridStripTexture(app, gSearchStrip, "search:" + std::to_string(app.searchTab),
                       searchCardsRef(app),
                       app.zone == Zone::SearchResults ? app.searchResultFocus : -1,
                       app.zone == Zone::SearchResults, app.searchResultScroll,
                       BOTTOM - SEARCH_GRID_TOP, warm);
  }
  const bool glesPage = app.page == Page::Home || app.page == Page::History ||
                        app.page == Page::Favorites ||
                        (app.page == Page::Search && app.searchDone) || glesFullPage || glesPlayer;
  const bool glesLoading = app.page == Page::History ? app.historyLoadingMore
                          : app.page == Page::Favorites ? app.favLoadingMore
                          : app.page == Page::Search ? searchActiveLoading(app)
                          : app.page == Page::Player ? false
                          : app.feedLoadingMore[app.homeTab];
  const bool glesBlocking = app.showKeyboard || app.showLogin || app.showAbout ||
                            app.showQuality ||
                            (app.page == Page::Player && app.toastOn());
  const bool glesTransient = app.toastOn() || glesLoading;
  if (glesTransient && app.page != Page::Player) {
    bool loadingPill = glesLoading && app.page != Page::Search;
    toastLayerTexture(app, loadingPill);
  } else if (app.page != Page::Player) {
    app.glesOverlayLayer = GlesLayer{};
  }
  const bool glesSkipSoftware =
      getenv("BILIRGDS_GLES_SKIP_SOFTWARE") && getenv("BILIRGDS_GLES_COMPOSITE") &&
      glesPage && !glesBlocking && app.glesChromeLayer.valid() &&
      (glesFullPage || app.glesCardsLayer.valid());
  if (glesSkipSoftware) {
    // Bottom is already composed from the cached GL layers below.
  } else if (app.page == Page::Live) {
    drawLiveBottom(app);
  } else if (app.page == Page::Player) {
    drawPlayer(app);
  } else {
    drawRail(app);
    switch (app.page) {
      case Page::Home:
        drawHome(app);
        break;
      case Page::Search:
        drawSearch(app);
        break;
      case Page::History:
        drawFeedPage(app, app.historyCards, app.histFocus, app.histScroll,
                     app.historyErr);
        break;
      case Page::Favorites:
        drawFeedPage(app, app.favCards, app.favFocus, app.favScroll,
                     app.favErr);
        break;
      case Page::Dynamic:
        drawDynamicPage(app);
        break;
      case Page::Profile:
        drawProfile(app);
        break;
      case Page::Settings:
        drawSettings(app);
        break;
      default: break;
    }
    drawBrowseModeBar(app);
  }

  if (app.showQuality) drawQuality(app);
  if (app.showKeyboard) drawKeyboard(app);
  if (app.showLogin) drawLogin(app);
  if (app.showAbout) drawAboutDialog(app);
  drawToast(app);
  if (getenv("BILIRGDS_GLES_COMPOSITE") && !headlessVideo() && glesPage &&
      !glesBlocking && app.glesChromeLayer.valid() &&
      (glesFullPage || app.glesCardsLayer.valid())) {
    // GL coordinates are relative to the 1024x768 bottom panel; the grid tops
    // are canvas coordinates (PANEL + ...).
    if (glesFullPage) {
      GlesLayer noCards;
      app.plat.presentBottomGles(app.glesChromeLayer, noCards, 0, 0, 0, 0, 0,
                                 &app.glesOverlayLayer);
    } else if (glesPlayer) {
      app.plat.presentBottomGles(app.glesChromeLayer, app.glesCardsLayer, 0, 90, 1024, 560,
                                 app.bodyScroll, &app.glesOverlayLayer);
    } else {
      int gridTop = app.page == Page::Search ? SEARCH_GRID_TOP : HOME_TOP;
      int scroll = app.page == Page::Search ? app.searchResultScroll
                   : app.page == Page::History ? app.histScroll
                   : app.page == Page::Favorites ? app.favScroll
                   : app.gridScroll;
      int cy = gridTop - 6 - PANEL;
      // 卡片层现在是"窗口"而不是整列，滚动量要减去窗口原点
      int layerScroll = std::max(0, scroll - gGridStripY0);
      int ch = std::min(BOTTOM - (cy + PANEL), app.glesCardsLayer.h - layerScroll);
      app.plat.presentBottomGles(app.glesChromeLayer, app.glesCardsLayer, CONTENT_X - 6, cy,
                                 app.glesCardsLayer.w, ch, layerScroll,
                                 &app.glesOverlayLayer);
    }
    // Player top is owned by libmpv while video is active; never overlay the
    // cached top preview there or the video and the UI alternate/flicker.
    if (app.glesTopLayer.valid() && app.page != Page::Player)
      app.plat.presentTopGles(app.glesTopLayer);
  }
  if (getenv("BILIRGDS_DUMP_LAYERS")) {
    static bool dumped = false;
    if (!dumped && app.glesTopLayer.valid() && app.glesCardsLayer.valid() &&
        app.glesChromeLayer.valid()) {
      dumped = true;
      bool a = writeLayerPPM(app.glesTopLayer, app.paths.data + "/gles-top.ppm");
      bool b = writeLayerPPM(app.glesCardsLayer, app.paths.data + "/gles-cards.ppm");
      bool d = writeLayerPPM(app.glesChromeLayer, app.paths.data + "/gles-chrome.ppm");
      fq::logInfo("gles layers dump top=%d cards=%d chrome=%d dims=%dx%d/%dx%d/%dx%d",
                  a ? 1 : 0, b ? 1 : 0, d ? 1 : 0, app.glesTopLayer.w, app.glesTopLayer.h,
                  app.glesCardsLayer.w, app.glesCardsLayer.h, app.glesChromeLayer.w,
                  app.glesChromeLayer.h);
    }
  }
  if (prof) {
    double pt3 = fq::nowSeconds();
    fq::logInfo("profile fill=%.1f top=%.1f content=%.1f total=%.1f page=%d",
                (pt1 - pt0) * 1000, (pt2 - pt1) * 1000, (pt3 - pt2) * 1000,
                (pt3 - pt0) * 1000, (int)app.page);
  }
}

}  // namespace duo
