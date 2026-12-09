#include "ui.h"

#include <dirent.h>
#include <cstdio>
#include <cstring>

#include <vector>

#include <cmath>
#include <cstring>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#include "stb_image.h"

namespace fq {

namespace theme {
SDL_Color withAlpha(SDL_Color c, int a) {
  c.a = static_cast<Uint8>(a < 0 ? 0 : (a > 255 ? 255 : a));
  return c;
}
SDL_Color mix(SDL_Color a, SDL_Color b, float t) {
  auto lerp = [t](int x, int y) {
    return static_cast<Uint8>(std::lround(x + (y - x) * t));
  };
  return SDL_Color{lerp(a.r, b.r), lerp(a.g, b.g), lerp(a.b, b.b), lerp(a.a, b.a)};
}
}  // namespace theme

namespace {
const ReaderTheme kThemes[kReaderThemeCount] = {
    {"纸白", {0xF4, 0xEC, 0xDE, 255}, {0x2A, 0x23, 0x1A, 255}, {0x8A, 0x7A, 0x64, 255}},
    {"米黄", {0xE7, 0xDA, 0xC2, 255}, {0x33, 0x29, 0x1C, 255}, {0x94, 0x83, 0x69, 255}},
    {"灰绿", {0xC7, 0xD4, 0xC2, 255}, {0x1F, 0x2A, 0x22, 255}, {0x5D, 0x71, 0x62, 255}},
    {"深灰", {0x24, 0x28, 0x2C, 255}, {0xD3, 0xD9, 0xDF, 255}, {0x8A, 0x94, 0x9E, 255}},
    {"纯黑", {0x08, 0x08, 0x09, 255}, {0xB6, 0xBD, 0xC6, 255}, {0x6E, 0x76, 0x80, 255}},
};
}  // namespace

const ReaderTheme& readerTheme(int index) {
  if (index < 0 || index >= kReaderThemeCount) return kThemes[0];
  return kThemes[index];
}

// ================================================================ Canvas
Canvas::Canvas(SDL_Renderer* r, const Paths& paths) : ren_(r), paths_(paths) {}

Canvas::~Canvas() {
  dropCache();
  for (auto& kv : textCache_) SDL_DestroyTexture(kv.second);
  textCache_.clear();
  for (auto& kv : imageCache_) SDL_DestroyTexture(kv.second);
  imageCache_.clear();
  for (auto& kv : fonts_) TTF_CloseFont(kv.second);
  fonts_.clear();
  if (TTF_WasInit()) TTF_Quit();
}

bool Canvas::loadFont(const std::string& path, int fallbackSize) {
  (void)fallbackSize;
  if (!TTF_WasInit() && TTF_Init() != 0) {
    logError("TTF_Init failed: %s", TTF_GetError());
    return false;
  }
  TTF_Font* f = TTF_OpenFont(path.c_str(), 26);
  if (!f) {
    logError("TTF_OpenFont failed (%s): %s", path.c_str(), TTF_GetError());
    return false;
  }
  fontPath_ = path;
  fonts_[26] = f;
  return true;
}

TTF_Font* Canvas::fontAt(int size) {
  if (size < 8) size = 8;
  auto it = fonts_.find(size);
  if (it != fonts_.end()) return it->second;
  if (fonts_.empty() || fontPath_.empty()) return fonts_.empty() ? nullptr : fonts_.begin()->second;
  // 每个尺寸独立句柄：避免 TTF_SetFontSize 反复清空 glyph 缓存
  TTF_Font* f = TTF_OpenFont(fontPath_.c_str(), size);
  if (!f) {
    logWarn("TTF_OpenFont(%d) failed: %s", size, TTF_GetError());
    fonts_[size] = fonts_.begin()->second;
    return fonts_[size];
  }
  fonts_[size] = f;
  return f;
}

int Canvas::lineHeight(int size) { return static_cast<int>(size * 1.45f); }

int Canvas::textHeight(int size) {
  TTF_Font* f = fontAt(size);
  return f ? TTF_FontHeight(f) : size;
}

static bool emojiStart(uint32_t cp) {
  return (cp >= 0x1F000 && cp <= 0x1FAFF) || (cp >= 0x2600 && cp <= 0x27BF) ||
         (cp >= 0x2B00 && cp <= 0x2BFF) || (cp >= 0x2190 && cp <= 0x21FF) ||
         (cp >= 0x2300 && cp <= 0x23FF) || (cp >= 0x25A0 && cp <= 0x25FF) ||
         (cp >= 0x2900 && cp <= 0x297F) || cp == 0x00A9 || cp == 0x00AE ||
         cp == 0x203C || cp == 0x2049 || cp == 0x2122 || cp == 0x2139 ||
         cp == 0x3030 || cp == 0x303D || cp == 0x3297 || cp == 0x3299;
}

static bool emojiExtras(uint32_t cp) {
  return cp == 0xFE0F || cp == 0xFE0E || (cp >= 0x1F3FB && cp <= 0x1F3FF) ||
         cp == 0x20E3 || (cp >= 0xE0020 && cp <= 0xE007F);
}

static std::string hexSeq(const std::vector<uint32_t>& v, bool skipFe0f) {
  char b[16];
  std::string o;
  for (size_t i = 0; i < v.size(); ++i) {
    if (skipFe0f && v[i] == 0xFE0F) continue;
    std::snprintf(b, sizeof(b), "%x", v[i]);
    if (!o.empty()) o += '-';
    o += b;
  }
  return o;
}

void Canvas::scanEmoji() {
  if (emojiScanned_) return;
  emojiScanned_ = true;
  std::string dir = paths_.assets + "/emoji";
  DIR* d = opendir(dir.c_str());
  if (!d) return;
  while (struct dirent* e = readdir(d)) {
    std::string n = e->d_name;
    if (n.size() <= 4 || n.substr(n.size() - 4) != ".png") continue;
    emojiKeys_.insert(n.substr(0, n.size() - 4));
  }
  closedir(d);
  logInfo("emoji atlas: %zu glyphs", emojiKeys_.size());
}

SDL_Texture* Canvas::emojiTexture(const std::string& key) {
  auto it = emojiCache_.find(key);
  if (it != emojiCache_.end()) return it->second;
  std::string path = paths_.assets + "/emoji/" + key + ".png";
  int w = 0, h = 0, comp = 0;
  stbi_uc* data = stbi_load(path.c_str(), &w, &h, &comp, 4);
  if (!data) return nullptr;
  SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormatFrom(data, w, h, 32, w * 4,
                                                        SDL_PIXELFORMAT_ABGR8888);
  SDL_Texture* tex = surf ? SDL_CreateTextureFromSurface(ren_, surf) : nullptr;
  if (surf) SDL_FreeSurface(surf);
  stbi_image_free(data);
  if (!tex) return nullptr;
  SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
  emojiCache_[key] = tex;
  emojiOrder_.push_back(key);
  while (emojiOrder_.size() > 180) {
    std::string k = emojiOrder_.front();
    emojiOrder_.pop_front();
    auto jt = emojiCache_.find(k);
    if (jt != emojiCache_.end()) {
      SDL_DestroyTexture(jt->second);
      emojiCache_.erase(jt);
    }
  }
  return tex;
}

std::vector<std::pair<bool, std::string>> Canvas::splitEmoji(const std::string& utf8, bool load) {
  std::vector<std::pair<bool, std::string>> out;
  if (utf8.empty()) return out;
  scanEmoji();
  if (emojiKeys_.empty()) {
    out.push_back({false, utf8});
    return out;
  }
  std::vector<uint32_t> cps = utf8Decode(utf8);
  std::string text;
  for (size_t i = 0; i < cps.size();) {
    uint32_t cp = cps[i];
    if (!emojiStart(cp)) {
      text += utf8Encode(cp);
      ++i;
      continue;
    }
    size_t j = i;
    std::vector<uint32_t> seq;
    seq.push_back(cps[j++]);
    // 国旗：两个 Regional Indicator
    if (cp >= 0x1F1E6 && cp <= 0x1F1FF && j < cps.size() && cps[j] >= 0x1F1E6 &&
        cps[j] <= 0x1F1FF) {
      seq.push_back(cps[j++]);
    }
    while (j < cps.size()) {
      uint32_t n = cps[j];
      if (emojiExtras(n)) {
        seq.push_back(n);
        ++j;
      } else if (n == 0x200D && j + 1 < cps.size()) {
        seq.push_back(n);
        seq.push_back(cps[j + 1]);
        j += 2;
      } else {
        break;
      }
    }
    std::string key;
    bool hasZwj = false, hasKeycap = false;
    for (uint32_t c : seq) {
      if (c == 0x200D) hasZwj = true;
      if (c == 0x20E3) hasKeycap = true;
    }
    auto has = [&](const std::string& k) { return emojiKeys_.count(k) > 0; };
    std::string full = hexSeq(seq, false);
    if (has(full)) key = full;
    if (key.empty()) {
      std::string noFe = hexSeq(seq, true);
      if (!noFe.empty() && has(noFe)) key = noFe;
    }
    if (key.empty() && seq.size() >= 1 && !hasZwj && !hasKeycap) {
      std::string base = hexSeq({cp}, false);
      if (has(base)) key = base;
    }
    if (!key.empty() && load && !emojiTexture(key)) key.clear();
    if (key.empty()) {
      text += utf8Encode(cp);
    } else {
      if (!text.empty()) {
        out.push_back({false, text});
        text.clear();
      }
      out.push_back({true, key});
    }
    i = j;
  }
  if (!text.empty()) out.push_back({false, text});
  return out;
}

int Canvas::measure(const std::string& utf8, int size) {
  TTF_Font* f = fontAt(size);
  if (!f || utf8.empty()) return 0;
  // Text metrics are queried many times per frame (centering, ellipsis,
  // wrapping). TTF_SizeUTF8 is not cheap for CJK; cache the result by
  // string+size. The card titles/meta are stable while scrolling.
  std::string key;
  key.reserve(utf8.size() + 8);
  key += std::to_string(size);
  key.push_back('\x1f');
  key += utf8;
  auto it = measureCache_.find(key);
  if (it != measureCache_.end()) return it->second;
  auto runs = splitEmoji(utf8, false);
  int total = 0;
  for (const auto& r : runs) {
    if (r.first) {
      total += emojiPx(size) + 1;
    } else {
      int w = 0, h = 0;
      if (TTF_SizeUTF8(f, r.second.c_str(), &w, &h) == 0) total += w;
    }
  }
  if (measureCache_.size() > 4096) measureCache_.clear();
  measureCache_[key] = total;
  return total;
}

SDL_Texture* Canvas::renderText(const std::string& utf8, int size, SDL_Color c) {
  TTF_Font* f = fontAt(size);
  if (!f) return nullptr;
  SDL_Surface* surf = TTF_RenderUTF8_Blended(f, utf8.c_str(), c);
  if (!surf) return nullptr;
  SDL_Texture* tex = SDL_CreateTextureFromSurface(ren_, surf);
  SDL_FreeSurface(surf);
  if (tex) SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
  return tex;
}

void Canvas::evictTextures() {
  constexpr size_t kMaxText = 420;
  while (textOrder_.size() > kMaxText) {
    TextKey k = textOrder_.front();
    textOrder_.pop_front();
    auto it = textCache_.find(k);
    if (it != textCache_.end()) {
      SDL_DestroyTexture(it->second);
      textCache_.erase(it);
    }
  }
}

void Canvas::text(const std::string& utf8, int x, int y, SDL_Color c, int size) {
  if (utf8.empty()) return;
  auto runs = splitEmoji(utf8, true);
  if (runs.size() != 1 || runs[0].first) {
    int cx = x;
    for (const auto& r : runs) {
      if (r.first) {
        SDL_Texture* tex = emojiTexture(r.second);
        int px = emojiPx(size);
        if (tex) {
          SDL_Rect dst{cx, y + (size >= 24 ? 2 : 1), px, px};
          SDL_RenderCopy(ren_, tex, nullptr, &dst);
        }
        cx += px + 1;
      } else {
        text(r.second, cx, y, c, size);
        cx += measure(r.second, size);
      }
    }
    return;
  }
  TextKey key{utf8, size, (static_cast<uint32_t>(c.r) << 24) | (static_cast<uint32_t>(c.g) << 16) |
                             (static_cast<uint32_t>(c.b) << 8) | c.a};
  auto it = textCache_.find(key);
  SDL_Texture* tex = nullptr;
  if (it != textCache_.end()) {
    tex = it->second;
  } else {
    tex = renderText(utf8, size, c);
    if (!tex) return;
    textCache_[key] = tex;
    textOrder_.push_back(key);
    evictTextures();
  }
  int w = 0, h = 0;
  SDL_QueryTexture(tex, nullptr, nullptr, &w, &h);
  SDL_Rect dst{x, y, w, h};
  SDL_RenderCopy(ren_, tex, nullptr, &dst);
}

void Canvas::textCenter(const std::string& utf8, int cx, int y, SDL_Color c, int size) {
  int w = measure(utf8, size);
  text(utf8, cx - w / 2, y, c, size);
}

void Canvas::textRight(const std::string& utf8, int right, int y, SDL_Color c, int size) {
  int w = measure(utf8, size);
  text(utf8, right - w, y, c, size);
}

int Canvas::textEllipsis(const std::string& utf8, int x, int y, int maxW, SDL_Color c, int size) {
  if (utf8.empty()) return 0;
  int w = measure(utf8, size);
  if (w <= maxW) {
    text(utf8, x, y, c, size);
    return w;
  }
  const std::string dots = "…";
  int dw = measure(dots, size);
  size_t n = utf8Length(utf8);
  std::string out;
  for (size_t i = n; i > 0; --i) {
    std::string cand = utf8Slice(utf8, 0, i);
    if (measure(cand, size) + dw <= maxW) {
      out = cand + dots;
      break;
    }
  }
  if (out.empty()) out = dots;
  text(out, x, y, c, size);
  return measure(out, size);
}

std::vector<std::string> Canvas::wrap(const std::string& utf8, int maxW, int size) {
  std::vector<std::string> lines;
  if (utf8.empty()) return lines;
  std::string line;
  int lineW = 0;
  for (uint32_t cp : utf8Decode(utf8)) {
    std::string ch = utf8Encode(cp);
    if (cp == '\n') {
      lines.push_back(line);
      line.clear();
      lineW = 0;
      continue;
    }
    int cw = measure(ch, size);
    if (lineW + cw > maxW && !line.empty()) {
      lines.push_back(line);
      line.clear();
      lineW = 0;
      if (cp == ' ') continue;
    }
    line += ch;
    lineW += cw;
  }
  if (!line.empty()) lines.push_back(line);
  return lines;
}

int Canvas::paragraph(const std::string& utf8, int x, int y, int maxW, int lineH, SDL_Color c,
                      int size, int maxLines) {
  auto lines = wrap(utf8, maxW, size);
  int n = static_cast<int>(lines.size());
  if (maxLines > 0 && n > maxLines) n = maxLines;
  for (int i = 0; i < n; ++i) {
    std::string l = lines[static_cast<size_t>(i)];
    if (maxLines > 0 && i == maxLines - 1 && static_cast<int>(lines.size()) > maxLines) {
      textEllipsis(l, x, y + i * lineH, maxW, c, size);
    } else {
      text(l, x, y + i * lineH, c, size);
    }
  }
  return n * lineH;
}

// ---------------------------------------------------------------- 图元
void Canvas::fill(SDL_Color c) {
  SDL_SetRenderDrawColor(ren_, c.r, c.g, c.b, c.a);
  SDL_RenderClear(ren_);
}

void Canvas::rect(const SDL_Rect& r, SDL_Color c) {
  // 遮罩层靠 alpha 生效，target 纹理上的混合模式默认可能是 NONE，这里显式打开
  if (c.a < 255) SDL_SetRenderDrawBlendMode(ren_, SDL_BLENDMODE_BLEND);
  SDL_SetRenderDrawColor(ren_, c.r, c.g, c.b, c.a);
  SDL_RenderFillRect(ren_, &r);
}

void Canvas::rectOutline(const SDL_Rect& r, int thick, SDL_Color c) {
  SDL_SetRenderDrawColor(ren_, c.r, c.g, c.b, c.a);
  for (int i = 0; i < thick; ++i) {
    SDL_Rect rr{r.x - i, r.y - i, r.w + 2 * i, r.h + 2 * i};
    SDL_RenderDrawRect(ren_, &rr);
  }
}

void Canvas::roundRect(const SDL_Rect& r, int radius, SDL_Color c) {
  if (r.w <= 0 || r.h <= 0) return;
  int rad = radius;
  if (rad > r.w / 2) rad = r.w / 2;
  if (rad > r.h / 2) rad = r.h / 2;
  if (c.a < 255) SDL_SetRenderDrawBlendMode(ren_, SDL_BLENDMODE_BLEND);
  SDL_SetRenderDrawColor(ren_, c.r, c.g, c.b, c.a);
  if (rad <= 0) {
    SDL_RenderFillRect(ren_, &r);
    return;
  }
  SDL_Rect mid{r.x, r.y + rad, r.w, r.h - 2 * rad};
  if (mid.h > 0) SDL_RenderFillRect(ren_, &mid);
  for (int i = 0; i < rad; ++i) {
    double dy = rad - i - 0.5;
    int dx = rad - static_cast<int>(std::lround(std::sqrt(static_cast<double>(rad * rad) - dy * dy)));
    SDL_Rect top{r.x + dx, r.y + i, r.w - 2 * dx, 1};
    SDL_Rect bot{r.x + dx, r.y + r.h - 1 - i, r.w - 2 * dx, 1};
    SDL_RenderFillRect(ren_, &top);
    SDL_RenderFillRect(ren_, &bot);
  }
}

void Canvas::roundRectTop(const SDL_Rect& r, int radius, SDL_Color c) {
  if (r.w <= 0 || r.h <= 0) return;
  int rad = radius;
  if (rad > r.w / 2) rad = r.w / 2;
  if (rad > r.h) rad = r.h;
  SDL_SetRenderDrawColor(ren_, c.r, c.g, c.b, c.a);
  SDL_Rect mid{r.x, r.y + rad, r.w, r.h - rad};
  SDL_RenderFillRect(ren_, &mid);
  for (int i = 0; i < rad; ++i) {
    double dy = rad - i - 0.5;
    int dx = rad - static_cast<int>(std::lround(std::sqrt(static_cast<double>(rad * rad) - dy * dy)));
    SDL_Rect top{r.x + dx, r.y + i, r.w - 2 * dx, 1};
    SDL_RenderFillRect(ren_, &top);
  }
}

void Canvas::roundRectOutline(const SDL_Rect& r, int radius, int thick, SDL_Color c) {
  if (r.w <= 0 || r.h <= 0 || thick <= 0) return;
  int rad = radius;
  if (rad > r.w / 2) rad = r.w / 2;
  if (rad > r.h / 2) rad = r.h / 2;
  if (rad < 0) rad = 0;
  const int w = r.w, h = r.h;
  const int ix = r.x + thick, iy = r.y + thick;
  const int iw = w - 2 * thick, ih = h - 2 * thick;
  const int irad = std::max(0, rad - thick);
  auto dx_at = [](int row, int height, int rr) -> int {
    if (rr <= 0 || row < 0 || row >= height) return 0;
    if (row < rr) {
      double dy = rr - row - 0.5;
      return rr - static_cast<int>(std::lround(std::sqrt(double(rr * rr) - dy * dy)));
    }
    if (row >= height - rr) {
      double dy = row - (height - rr) + 0.5;
      return rr - static_cast<int>(std::lround(std::sqrt(double(rr * rr) - dy * dy)));
    }
    return 0;
  };
  SDL_SetRenderDrawColor(ren_, c.r, c.g, c.b, c.a);
  // One continuous ring: for every row, fill the outer span minus the inner
  // span. Drawing separate arcs and lines leaves 1-3 px notches where the arc's
  // slope changes faster than one pixel per row.
  for (int row = 0; row < h; ++row) {
    int dxo = dx_at(row, h, rad);
    int xo0 = r.x + dxo, xo1 = r.x + w - 1 - dxo;
    if (xo1 < xo0) continue;
    bool inInner = iw > 0 && ih > 0 && row >= thick && row < h - thick;
    if (!inInner) {
      SDL_Rect s{xo0, r.y + row, xo1 - xo0 + 1, 1};
      SDL_RenderFillRect(ren_, &s);
      continue;
    }
    int irow = row - thick;
    int dxi = dx_at(irow, ih, irad);
    int xi0 = ix + dxi, xi1 = ix + iw - 1 - dxi;
    if (xi0 > xo0) {
      SDL_Rect s{xo0, r.y + row, xi0 - xo0, 1};
      SDL_RenderFillRect(ren_, &s);
    }
    if (xi1 < xo1) {
      SDL_Rect s{xi1 + 1, r.y + row, xo1 - xi1, 1};
      SDL_RenderFillRect(ren_, &s);
    }
  }
}

void Canvas::hline(int x0, int x1, int y, SDL_Color c) {
  SDL_SetRenderDrawColor(ren_, c.r, c.g, c.b, c.a);
  SDL_RenderDrawLine(ren_, x0, y, x1, y);
}

void Canvas::vline(int x, int y0, int y1, SDL_Color c) {
  SDL_SetRenderDrawColor(ren_, c.r, c.g, c.b, c.a);
  SDL_RenderDrawLine(ren_, x, y0, x, y1);
}

void Canvas::circle(int cx, int cy, int radius, SDL_Color c) {
  SDL_SetRenderDrawColor(ren_, c.r, c.g, c.b, c.a);
  for (int dy = -radius; dy <= radius; ++dy) {
    int dx = static_cast<int>(std::lround(std::sqrt(static_cast<double>(radius * radius - dy * dy))));
    SDL_RenderDrawLine(ren_, cx - dx, cy + dy, cx + dx, cy + dy);
  }
}

void Canvas::circleOutline(int cx, int cy, int radius, int thick, SDL_Color c) {
  for (int t = 0; t < thick; ++t) {
    SDL_SetRenderDrawColor(ren_, c.r, c.g, c.b, c.a);
    int rr = radius - t;
    if (rr <= 0) break;
    for (int a = 0; a < 360; a += 2) {
      double rad = a * 3.14159265 / 180.0;
      int x = cx + static_cast<int>(std::lround(rr * std::cos(rad)));
      int y = cy + static_cast<int>(std::lround(rr * std::sin(rad)));
      SDL_RenderDrawPoint(ren_, x, y);
    }
  }
}

void Canvas::triangle(int x0, int y0, int x1, int y1, int x2, int y2, SDL_Color c) {
  SDL_SetRenderDrawColor(ren_, c.r, c.g, c.b, c.a);
  SDL_RenderDrawLine(ren_, x0, y0, x1, y1);
  SDL_RenderDrawLine(ren_, x1, y1, x2, y2);
  SDL_RenderDrawLine(ren_, x2, y2, x0, y0);
}

void Canvas::line(int x0, int y0, int x1, int y1, int thick, SDL_Color c) {
  if (thick <= 1) {
    SDL_SetRenderDrawColor(ren_, c.r, c.g, c.b, c.a);
    SDL_RenderDrawLine(ren_, x0, y0, x1, y1);
    return;
  }
  float dx = (float)(x1 - x0), dy = (float)(y1 - y0);
  float len = std::sqrt(dx * dx + dy * dy);
  if (len < 0.01f) return;
  float nx = -dy / len * (thick * 0.5f), ny = dx / len * (thick * 0.5f);
  SDL_Vertex v[4];
  SDL_Color col{c.r, c.g, c.b, c.a};
  v[0].position = {x0 + nx, y0 + ny}; v[0].color = col;
  v[1].position = {x1 + nx, y1 + ny}; v[1].color = col;
  v[2].position = {x1 - nx, y1 - ny}; v[2].color = col;
  v[3].position = {x0 - nx, y0 - ny}; v[3].color = col;
  for (int i = 0; i < 4; ++i) v[i].tex_coord = {0, 0};
  const int idx[6] = {0, 1, 2, 0, 2, 3};
  SDL_RenderGeometry(ren_, nullptr, v, 4, idx, 6);
}

void Canvas::shadow(const SDL_Rect& r, int radius, int spread, int alpha) {
  for (int i = spread; i > 0; --i) {
    SDL_Rect rr{r.x - i, r.y - i + 2, r.w + 2 * i, r.h + 2 * i};
    roundRect(rr, radius + i, theme::withAlpha(SDL_Color{0, 0, 0, 255},
                                               static_cast<int>(alpha * (1.0f - static_cast<float>(i) / spread) * 0.5f)));
  }
}

void Canvas::gradientV(const SDL_Rect& r, SDL_Color top, SDL_Color bottom) {
  if (r.w <= 0 || r.h <= 0) return;
  SDL_SetRenderDrawBlendMode(ren_, SDL_BLENDMODE_BLEND);
  const int kSteps = 64;
  int step = std::max(1, (r.h + kSteps - 1) / kSteps);
  for (int y = 0; y < r.h; y += step) {
    int hh = std::min(step, r.h - y);
    float t = r.h > 1 ? static_cast<float>(y) / static_cast<float>(r.h - 1) : 0.f;
    SDL_Color c = theme::mix(top, bottom, t);
    SDL_SetRenderDrawColor(ren_, c.r, c.g, c.b, c.a);
    SDL_Rect row{r.x, r.y + y, r.w, hh};
    SDL_RenderFillRect(ren_, &row);
  }
}

void Canvas::gradientVTop(const SDL_Rect& r, int radius, SDL_Color top, SDL_Color bottom) {
  if (r.w <= 0 || r.h <= 0) return;
  SDL_SetRenderDrawBlendMode(ren_, SDL_BLENDMODE_BLEND);
  int rad = std::min(radius, std::min(r.w / 2, r.h / 2));
  for (int y = 0; y < r.h; ++y) {
    int dx = 0;
    if (rad > 0 && y < rad) {
      double dy = rad - y - 0.5;
      dx = rad - static_cast<int>(std::lround(std::sqrt(double(rad * rad) - dy * dy)));
    }
    float t = r.h > 1 ? static_cast<float>(y) / static_cast<float>(r.h - 1) : 0.f;
    SDL_Color c = theme::mix(top, bottom, t);
    SDL_SetRenderDrawColor(ren_, c.r, c.g, c.b, c.a);
    SDL_Rect row{r.x + dx, r.y + y, r.w - 2 * dx, 1};
    SDL_RenderFillRect(ren_, &row);
  }
}

void Canvas::fadeEdges(const SDL_Rect& r, int topH, int botH, SDL_Color base) {
  if (r.w <= 0 || r.h <= 0) return;
  SDL_SetRenderDrawBlendMode(ren_, SDL_BLENDMODE_BLEND);
  const int kStep = 3;
  for (int y = 0; y < topH && y < r.h; y += kStep) {
    float t = static_cast<float>(y) / std::max(1, topH);
    SDL_Color c = theme::withAlpha(base, static_cast<int>(255 * (1.0f - t)));
    SDL_SetRenderDrawColor(ren_, c.r, c.g, c.b, c.a);
    SDL_Rect row{r.x, r.y + y, r.w, std::min(kStep, std::min(topH, r.h) - y)};
    SDL_RenderFillRect(ren_, &row);
  }
  for (int y = 0; y < botH && y < r.h; y += kStep) {
    float t = static_cast<float>(y) / std::max(1, botH);
    SDL_Color c = theme::withAlpha(base, static_cast<int>(255 * (1.0f - t)));
    SDL_SetRenderDrawColor(ren_, c.r, c.g, c.b, c.a);
    SDL_Rect row{r.x, r.y + r.h - y - std::min(kStep, std::min(botH, r.h) - y), r.w,
                 std::min(kStep, std::min(botH, r.h) - y)};
    SDL_RenderFillRect(ren_, &row);
  }
}

// ---------------------------------------------------------------- 图片
SDL_Texture* Canvas::image(const std::string& filePath, const std::string& cacheKey, int maxSide) {
  auto it = imageCache_.find(cacheKey);
  if (it != imageCache_.end()) {
    // LRU：命中后提到队尾
    for (size_t i = 0; i < imageOrder_.size(); ++i) {
      if (imageOrder_[i] == cacheKey) {
        imageOrder_.erase(imageOrder_.begin() + static_cast<long>(i));
        break;
      }
    }
    imageOrder_.push_back(cacheKey);
    return it->second;
  }
  int w = 0, h = 0, comp = 0;
  stbi_uc* data = stbi_load(filePath.c_str(), &w, &h, &comp, 4);
  if (!data) return nullptr;

  // 封面不需要原图：最长边压到 kMaxImageSide（最近邻即可，头像/封面在 1024 屏上看不出）
  const int kMaxImageSide = maxSide > 0 ? maxSide : 420;
  int tw = w, th = h;
  const unsigned char* pixels = data;
  std::vector<unsigned char> scaled;
  if (w > kMaxImageSide || h > kMaxImageSide) {
    double s = static_cast<double>(kMaxImageSide) / std::max(w, h);
    tw = std::max(1, static_cast<int>(w * s));
    th = std::max(1, static_cast<int>(h * s));
    scaled.resize(static_cast<size_t>(tw) * th * 4);
    for (int y = 0; y < th; ++y) {
      int sy = static_cast<int>(static_cast<long long>(y) * h / th);
      const unsigned char* srow = data + static_cast<size_t>(sy) * w * 4;
      unsigned char* drow = &scaled[static_cast<size_t>(y) * tw * 4];
      for (int x = 0; x < tw; ++x) {
        int sx = static_cast<int>(static_cast<long long>(x) * w / tw);
        const unsigned char* s = srow + static_cast<size_t>(sx) * 4;
        unsigned char* d = drow + static_cast<size_t>(x) * 4;
        d[0] = s[0];
        d[1] = s[1];
        d[2] = s[2];
        d[3] = s[3];
      }
    }
    pixels = scaled.data();
  }

  SDL_Texture* tex = SDL_CreateTexture(ren_, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, tw, th);
  if (tex) {
    SDL_UpdateTexture(tex, nullptr, pixels, tw * 4);
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    imageCache_[cacheKey] = tex;
    imageOrder_.push_back(cacheKey);
    evictImages();
  }
  stbi_image_free(data);
  return tex;
}

SDL_Texture* Canvas::imageRounded(const std::string& filePath, const std::string& cacheKey,
                                   int maxSide, int radius, float cropAspect, bool topOnly) {
  auto it = imageCache_.find(cacheKey);
  if (it != imageCache_.end()) return it->second;
  int w = 0, h = 0, comp = 0;
  stbi_uc* data = stbi_load(filePath.c_str(), &w, &h, &comp, 4);
  if (!data) return nullptr;
  const int lim = maxSide > 0 ? maxSide : 420;
  int tw = w, th = h;
  std::vector<unsigned char> scaled;
  const unsigned char* pixels = data;
  if (w > lim || h > lim) {
    double s = static_cast<double>(lim) / std::max(w, h);
    tw = std::max(1, static_cast<int>(w * s));
    th = std::max(1, static_cast<int>(h * s));
    scaled.resize(static_cast<size_t>(tw) * th * 4);
    for (int y = 0; y < th; ++y) {
      int sy = static_cast<int>(static_cast<long long>(y) * h / th);
      const unsigned char* srow = data + static_cast<size_t>(sy) * w * 4;
      unsigned char* drow = scaled.data() + static_cast<size_t>(y) * tw * 4;
      for (int x = 0; x < tw; ++x) {
        int sx = static_cast<int>(static_cast<long long>(x) * w / tw);
        const unsigned char* s = srow + static_cast<size_t>(sx) * 4;
        unsigned char* d = drow + static_cast<size_t>(x) * 4;
        d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3];
      }
    }
    pixels = scaled.data();
  }
  // 需要的话先按目标宽高比中心裁切，避免拉伸变形
  std::vector<unsigned char> cropped;
  if (cropAspect > 0.01f) {
    int cw = tw, ch = static_cast<int>(tw / cropAspect);
    if (ch > th) { ch = th; cw = static_cast<int>(th * cropAspect); }
    if (cw < tw || ch < th) {
      int ox = (tw - cw) / 2, oy = (th - ch) / 2;
      cropped.resize(static_cast<size_t>(cw) * ch * 4);
      for (int y = 0; y < ch; ++y) {
        memcpy(cropped.data() + static_cast<size_t>(y) * cw * 4,
               pixels + (static_cast<size_t>(oy + y) * tw + ox) * 4,
               static_cast<size_t>(cw) * 4);
      }
      tw = cw; th = ch;
      pixels = cropped.data();
    }
  }
  // 圆角 alpha：按到圆心的距离做 1px 抗锯齿
  std::vector<unsigned char> masked(static_cast<size_t>(tw) * th * 4);
  memcpy(masked.data(), pixels, masked.size());
  const int r = std::min(radius, std::min(tw, th) / 2);
  // 只处理四个角的 r×r 区域：整图逐像素 sqrt 在 1280 上会卡住主线程
  auto clamp01 = [](double v) { return v < 0 ? 0.0 : (v > 1 ? 1.0 : v); };
  auto corner = [&](int x0, int y0) {
    for (int y = 0; y < r; ++y) {
      int gy = y0 + y;
      int cy = y0 == 0 ? r : th - 1 - r;
      for (int x = 0; x < r; ++x) {
        int gx = x0 + x;
        int cx = x0 == 0 ? r : tw - 1 - r;
        double d = std::sqrt(double(gx - cx) * (gx - cx) + double(gy - cy) * (gy - cy));
        double a = clamp01(r - d + 0.5);
        if (a < 1.0) {
          size_t idx = (static_cast<size_t>(gy) * tw + gx) * 4 + 3;
          masked[idx] = static_cast<unsigned char>(masked[idx] * a);
        }
      }
    }
  };
  if (r > 0) {
    corner(0, 0);
    corner(tw - r, 0);
    if (!topOnly) {
      corner(0, th - r);
      corner(tw - r, th - r);
    }
  }
  SDL_Texture* tex = SDL_CreateTexture(ren_, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, tw, th);
  if (tex) {
    SDL_UpdateTexture(tex, nullptr, masked.data(), tw * 4);
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    imageCache_[cacheKey] = tex;
    imageOrder_.push_back(cacheKey);
    evictImages();
  }
  stbi_image_free(data);
  return tex;
}

void Canvas::evictImages() {
  constexpr size_t kMaxImages = 24;
  while (imageOrder_.size() > kMaxImages) {
    std::string k = imageOrder_.front();
    imageOrder_.pop_front();
    auto it = imageCache_.find(k);
    if (it != imageCache_.end()) {
      SDL_DestroyTexture(it->second);
      imageCache_.erase(it);
    }
  }
}

void Canvas::drawImageTint(SDL_Texture* tex, const SDL_Rect& dst, SDL_Color tint) {
  if (!tex) return;
  SDL_SetTextureColorMod(tex, tint.r, tint.g, tint.b);
  SDL_SetTextureAlphaMod(tex, tint.a);
  SDL_RenderCopy(ren_, tex, nullptr, &dst);
  SDL_SetTextureColorMod(tex, 255, 255, 255);
  SDL_SetTextureAlphaMod(tex, 255);
}

void Canvas::drawImage(SDL_Texture* tex, const SDL_Rect& dst) {
  if (!tex) return;
  SDL_RenderCopy(ren_, tex, nullptr, &dst);
}

void Canvas::drawImageRotated(SDL_Texture* tex, const SDL_Rect& dst, double angle) {
  if (!tex) return;
  SDL_RenderCopyEx(ren_, tex, nullptr, &dst, angle, nullptr, SDL_FLIP_NONE);
}

void Canvas::drawImageCover(SDL_Texture* tex, const SDL_Rect& dst) {
  if (!tex) return;
  int tw = 0, th = 0;
  SDL_QueryTexture(tex, nullptr, nullptr, &tw, &th);
  if (tw <= 0 || th <= 0) return;
  float srcAspect = static_cast<float>(tw) / static_cast<float>(th);
  float dstAspect = static_cast<float>(dst.w) / static_cast<float>(dst.h);
  SDL_Rect src{0, 0, tw, th};
  if (srcAspect > dstAspect) {
    int nw = static_cast<int>(static_cast<float>(th) * dstAspect);
    src.x = (tw - nw) / 2;
    src.w = nw;
  } else {
    int nh = static_cast<int>(static_cast<float>(tw) / dstAspect);
    src.y = (th - nh) / 2;
    src.h = nh;
  }
  SDL_RenderCopy(ren_, tex, &src, &dst);
}

void Canvas::drawImageCoverAlpha(SDL_Texture* tex, const SDL_Rect& dst, int alpha) {
  if (!tex) return;
  int tw = 0, th = 0;
  SDL_QueryTexture(tex, nullptr, nullptr, &tw, &th);
  if (tw <= 0 || th <= 0) return;
  float srcAspect = static_cast<float>(tw) / static_cast<float>(th);
  float dstAspect = static_cast<float>(dst.w) / static_cast<float>(dst.h);
  SDL_Rect src{0, 0, tw, th};
  if (srcAspect > dstAspect) {
    int nw = static_cast<int>(static_cast<float>(th) * dstAspect);
    src.x = (tw - nw) / 2;
    src.w = nw;
  } else {
    int nh = static_cast<int>(static_cast<float>(tw) / dstAspect);
    src.y = (th - nh) / 2;
    src.h = nh;
  }
  SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
  SDL_SetTextureAlphaMod(tex, static_cast<Uint8>(alpha));
  SDL_RenderCopy(ren_, tex, &src, &dst);
  SDL_SetTextureAlphaMod(tex, 255);
}

static void blurRgba(std::vector<Uint8>& px, int w, int h, int radius, int passes) {
  if (radius <= 0 || passes <= 0) return;
  std::vector<Uint8> tmp(px.size());
  auto pass = [&](std::vector<Uint8>& in, std::vector<Uint8>& out, bool horizontal) {
    int outer = horizontal ? h : w;
    int inner = horizontal ? w : h;
    int win = radius * 2 + 1;
    for (int o = 0; o < outer; ++o) {
      int sum[4] = {0, 0, 0, 0};
      auto at = [&](int i) -> Uint8* {
        int x = horizontal ? i : o;
        int y = horizontal ? o : i;
        return in.data() + (static_cast<size_t>(y) * w + x) * 4;
      };
      for (int i = -radius; i <= radius; ++i) {
        Uint8* p = at(std::max(0, std::min(inner - 1, i)));
        for (int c = 0; c < 4; ++c) sum[c] += p[c];
      }
      for (int i = 0; i < inner; ++i) {
        Uint8* d = out.data() + (static_cast<size_t>(horizontal ? o : i) * w +
                                 (horizontal ? i : o)) * 4;
        for (int c = 0; c < 4; ++c) d[c] = static_cast<Uint8>(sum[c] / win);
        Uint8* add = at(std::max(0, std::min(inner - 1, i + radius + 1)));
        Uint8* sub = at(std::max(0, std::min(inner - 1, i - radius)));
        for (int c = 0; c < 4; ++c) sum[c] += add[c] - sub[c];
      }
    }
  };
  for (int p = 0; p < passes; ++p) {
    pass(px, tmp, true);
    pass(tmp, px, false);
  }
}

void Canvas::drawImageCoverBlurred(SDL_Texture* tex, const SDL_Rect& dst, int alpha) {
  if (!tex) return;
  int tw = 0, th = 0;
  SDL_QueryTexture(tex, nullptr, nullptr, &tw, &th);
  if (tw <= 0 || th <= 0) return;
  float srcAspect = static_cast<float>(tw) / static_cast<float>(th);
  float dstAspect = static_cast<float>(dst.w) / static_cast<float>(dst.h);
  SDL_Rect src{0, 0, tw, th};
  if (srcAspect > dstAspect) {
    int nw = static_cast<int>(static_cast<float>(th) * dstAspect);
    src.x = (tw - nw) / 2;
    src.w = nw;
  } else {
    int nh = static_cast<int>(static_cast<float>(tw) / dstAspect);
    src.y = (th - nh) / 2;
    src.h = nh;
  }
  // Match Qmunana's frosted background: render the cover at 256x192,
  // box-blur it (radius 9, 3 passes), then scale the blurred result back up.
  static SDL_Texture* small = nullptr;
  static SDL_Texture* blurred = nullptr;
  static SDL_Texture* cachedSource = nullptr;
  static SDL_Renderer* owner = nullptr;
  constexpr int bw = 256, bh = 192;
  if (owner != ren_) {
    if (small) SDL_DestroyTexture(small);
    if (blurred) SDL_DestroyTexture(blurred);
    small = SDL_CreateTexture(ren_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, bw, bh);
    blurred = SDL_CreateTexture(ren_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, bw, bh);
    cachedSource = nullptr;
    owner = ren_;
  }
  if (!small || !blurred) return;
  if (cachedSource != tex) {
    SDL_Texture* prevTarget = SDL_GetRenderTarget(ren_);
    SDL_SetRenderTarget(ren_, small);
    SDL_SetRenderDrawColor(ren_, 0, 0, 0, 255);
    SDL_RenderClear(ren_);
    SDL_RenderCopy(ren_, tex, &src, nullptr);
    std::vector<Uint8> px(static_cast<size_t>(bw) * bh * 4);
    bool readOk = SDL_RenderReadPixels(ren_, nullptr, SDL_PIXELFORMAT_ARGB8888,
                                       px.data(), bw * 4) == 0;
    SDL_SetRenderTarget(ren_, prevTarget);
    if (!readOk) return;
    blurRgba(px, bw, bh, 9, 3);
    SDL_UpdateTexture(blurred, nullptr, px.data(), bw * 4);
    cachedSource = tex;
  }
  SDL_SetTextureBlendMode(blurred, SDL_BLENDMODE_BLEND);
  SDL_SetTextureScaleMode(blurred, SDL_ScaleModeLinear);
  SDL_SetTextureAlphaMod(blurred, static_cast<Uint8>(alpha));
  SDL_RenderCopy(ren_, blurred, nullptr, &dst);
  SDL_SetTextureAlphaMod(blurred, 255);
}

void Canvas::coverPlaceholder(const SDL_Rect& dst, const std::string& title) {
  // 竖向渐变底
  SDL_Color top = theme::mix(SDL_Color{0x24, 0x33, 0x45, 255}, SDL_Color{0x1A, 0x24, 0x30, 255}, 0.5f);
  SDL_Color bot{0x14, 0x1C, 0x26, 255};
  for (int y = 0; y < dst.h; ++y) {
    float t = static_cast<float>(y) / (dst.h > 1 ? dst.h - 1 : 1);
    SDL_Color c = theme::mix(top, bot, t);
    rect(SDL_Rect{dst.x, dst.y + y, dst.w, 1}, c);
  }
  std::string ch = utf8Head(title.empty() ? "书" : title, 1);
  int fs = std::max(18, std::min(dst.w, dst.h) / 3);
  int w = measure(ch, fs);
  int lh = lineHeight(fs);
  text(ch, dst.x + (dst.w - w) / 2, dst.y + (dst.h - lh) / 2, theme::withAlpha(theme::TEXT, 210), fs);
}

void Canvas::dropCache() {
  if (cache_) {
    SDL_DestroyTexture(cache_);
    cache_ = nullptr;
  }
  cacheW_ = cacheH_ = 0;
  cachePrevTarget_ = nullptr;
}

void Canvas::beginCache(int w, int h) {
  if (!ren_ || w <= 0 || h <= 0) return;
  if (!cache_ || cacheW_ != w || cacheH_ != h) {
    dropCache();
    cache_ = SDL_CreateTexture(ren_, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, w, h);
    if (!cache_) return;
    SDL_SetTextureBlendMode(cache_, SDL_BLENDMODE_BLEND);
    cacheW_ = w;
    cacheH_ = h;
  }
  cachePrevTarget_ = SDL_GetRenderTarget(ren_);
  SDL_SetRenderTarget(ren_, cache_);
  SDL_SetRenderDrawBlendMode(ren_, SDL_BLENDMODE_BLEND);
  SDL_SetRenderDrawColor(ren_, 0, 0, 0, 0);
  SDL_RenderClear(ren_);
}

void Canvas::endCache() {
  if (!ren_ || !cache_) return;
  SDL_SetRenderTarget(ren_, cachePrevTarget_);
  cachePrevTarget_ = nullptr;
}

void Canvas::drawCache(int x, int y) {
  if (!ren_ || !cache_) return;
  SDL_Rect src{0, 0, cacheW_, cacheH_};
  SDL_Rect dst{x, y, cacheW_, cacheH_};
  SDL_RenderCopy(ren_, cache_, &src, &dst);
}

void Canvas::drawCacheOpaque(int x, int y) {
  if (!ren_ || !cache_) return;
  SDL_SetTextureBlendMode(cache_, SDL_BLENDMODE_NONE);
  SDL_Rect src{0, 0, cacheW_, cacheH_};
  SDL_Rect dst{x, y, cacheW_, cacheH_};
  SDL_RenderCopy(ren_, cache_, &src, &dst);
  SDL_SetTextureBlendMode(cache_, SDL_BLENDMODE_BLEND);
}

void Canvas::drawCacheRotated(int cx, int cy, double angle) {
  if (!ren_ || !cache_) return;
  SDL_Rect dst{cx - cacheW_ / 2, cy - cacheH_ / 2, cacheW_, cacheH_};
  SDL_RenderCopyEx(ren_, cache_, nullptr, &dst, angle, nullptr, SDL_FLIP_NONE);
}

void Canvas::setClip(const SDL_Rect& r) { SDL_RenderSetClipRect(ren_, &r); }
void Canvas::clearClip() { SDL_RenderSetClipRect(ren_, nullptr); }

}  // namespace fq
