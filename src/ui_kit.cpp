// bili_music —— 通用绘制组件实现
#include "ui_kit.h"

#include <cmath>
#include <cstdio>

namespace fq {
namespace kit {
namespace {

void thickLine(Canvas& c, int x0, int y0, int x1, int y1, int thick, SDL_Color col) {
  if (thick <= 1) {
    SDL_SetRenderDrawBlendMode(c.renderer(), SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(c.renderer(), col.r, col.g, col.b, col.a);
    SDL_RenderDrawLine(c.renderer(), x0, y0, x1, y1);
    return;
  }
  // 用短线段堆叠近似粗线
  int steps = std::max(std::abs(x1 - x0), std::abs(y1 - y0));
  if (steps <= 0) steps = 1;
  double dx = static_cast<double>(x1 - x0) / steps;
  double dy = static_cast<double>(y1 - y0) / steps;
  for (int i = 0; i <= steps; ++i) {
    int px = static_cast<int>(x0 + dx * i);
    int py = static_cast<int>(y0 + dy * i);
    c.circle(px, py, thick / 2 > 0 ? thick / 2 : 1, col);
  }
}

}  // namespace

void iconPlay(Canvas& c, int cx, int cy, int s, SDL_Color col) {
  int w = s * 7 / 10;
  int h = s / 2;
  int th = std::max(2, s / 6);  // 与暂停条同级的线宽
  // 包围盒严格居中；描边画粗，避免小尺寸三角看起来只有一根细线
  c.line(cx - w / 2, cy - h, cx - w / 2, cy + h, th, col);
  c.line(cx - w / 2, cy - h, cx + w / 2, cy, th, col);
  c.line(cx - w / 2, cy + h, cx + w / 2, cy, th, col);
}

void iconPause(Canvas& c, int cx, int cy, int s, SDL_Color col) {
  int w = s / 5;
  int h = s / 2;
  c.roundRect(SDL_Rect{cx - w - 3, cy - h, w, h * 2}, 2, col);
  c.roundRect(SDL_Rect{cx + 3, cy - h, w, h * 2}, 2, col);
}

void iconNext(Canvas& c, int cx, int cy, int s, SDL_Color col) {
  int h = s / 2;
  int w = s / 3;
  c.triangle(cx - w, cy - h, cx - w, cy + h, cx + w / 2, cy, col);
  c.rect(SDL_Rect{cx + w / 2 + 1, cy - h, 3, h * 2}, col);
}

void iconPrev(Canvas& c, int cx, int cy, int s, SDL_Color col) {
  int h = s / 2;
  int w = s / 3;
  c.triangle(cx + w, cy - h, cx + w, cy + h, cx - w / 2, cy, col);
  c.rect(SDL_Rect{cx - w / 2 - 4, cy - h, 3, h * 2}, col);
}

void iconHeart(Canvas& c, int cx, int cy, int s, SDL_Color col, bool filled) {
  int r = s / 4;
  int top = cy - r;
  if (filled) {
    c.circle(cx - r, top, r, col);
    c.circle(cx + r, top, r, col);
    c.triangle(cx - r * 2 + 1, top + 2, cx + r * 2 - 1, top + 2, cx, cy + s / 2 - 1, col);
  } else {
    c.circleOutline(cx - r, top, r, 2, col);
    c.circleOutline(cx + r, top, r, 2, col);
    thickLine(c, cx - r * 2 + 1, top + 3, cx, cy + s / 2 - 1, 2, col);
    thickLine(c, cx + r * 2 - 1, top + 3, cx, cy + s / 2 - 1, 2, col);
  }
}

void iconSearch(Canvas& c, int cx, int cy, int s, SDL_Color col) {
  int r = s / 2 - 3;
  c.circleOutline(cx - 2, cy - 2, r, 2, col);
  thickLine(c, cx + r - 4, cy + r - 4, cx + s / 2 - 1, cy + s / 2 - 1, 3, col);
}

void iconLibrary(Canvas& c, int cx, int cy, int s, SDL_Color col) {
  int w = s / 2;
  int gap = s / 5;
  for (int i = -1; i <= 1; ++i) {
    c.roundRect(SDL_Rect{cx - w / 2, cy + i * gap - 2, w, 3}, 1, col);
  }
  c.circle(cx - w / 2 - 4, cy - gap - 1, 2, col);
  c.circle(cx - w / 2 - 4, cy, 2, col);
  c.circle(cx - w / 2 - 4, cy + gap - 1, 2, col);
}

void iconSettings(Canvas& c, int cx, int cy, int s, SDL_Color col) {
  int r = s / 2 - 4;
  c.circleOutline(cx, cy, r, 2, col);
  for (int i = 0; i < 8; ++i) {
    double a = i * 3.14159265 / 4.0;
    int x = cx + static_cast<int>(std::cos(a) * (r + 2));
    int y = cy + static_cast<int>(std::sin(a) * (r + 2));
    c.rect(SDL_Rect{x - 1, y - 1, 3, 3}, col);
  }
}

void iconUser(Canvas& c, int cx, int cy, int s, SDL_Color col) {
  int r = s / 4;
  c.circle(cx, cy - r, r, col);
  c.roundRect(SDL_Rect{cx - s / 2 + 2, cy + 1, s - 4, s / 2}, s / 4, col);
}

void iconDisc(Canvas& c, int cx, int cy, int s, SDL_Color col) {
  int r = s / 2;
  c.circleOutline(cx, cy, r, 2, col);
  c.circle(cx, cy, r / 5, col);
}

void iconVolume(Canvas& c, int cx, int cy, int s, SDL_Color col) {
  int h = s / 3;
  c.triangle(cx - s / 3, cy - h / 2, cx - s / 3, cy + h / 2, cx - s / 6, cy + h, col);
  c.rect(SDL_Rect{cx - s / 3, cy - h / 2, 2, h}, col);
  c.circleOutline(cx + 2, cy, s / 4, 2, col);
}

void iconBack(Canvas& c, int cx, int cy, int s, SDL_Color col) {
  thickLine(c, cx - s / 4, cy, cx + s / 4, cy, 2, col);
  thickLine(c, cx - s / 4, cy, cx, cy - s / 4, 2, col);
  thickLine(c, cx - s / 4, cy, cx, cy + s / 4, 2, col);
}

void iconWifi(Canvas& c, int cx, int cy, int s, SDL_Color col) {
  for (int i = 0; i < 3; ++i) {
    int r = s / 2 - i * (s / 6);
    SDL_Rect box{cx - r, cy - r + 4, r * 2, r * 2};
    (void)box;
    c.circleOutline(cx, cy + 4, r, 2, col);
  }
  c.circle(cx, cy + s / 3, 2, col);
}

void progress(Canvas& c, const SDL_Rect& r, double ratio, SDL_Color fg, SDL_Color bg) {
  if (ratio < 0) ratio = 0;
  if (ratio > 1) ratio = 1;
  c.roundRect(r, r.h / 2, bg);
  int w = static_cast<int>(r.w * ratio);
  if (w > 3) {
    c.roundRect(SDL_Rect{r.x, r.y, w, r.h}, r.h / 2, fg);
    c.circle(r.x + w, r.y + r.h / 2, r.h / 2 + 2, fg);
  }
}

int chip(Canvas& c, int x, int y, const std::string& text, SDL_Color bg, SDL_Color fg, int size) {
  int tw = c.measure(text, size);
  int w = tw + 24;
  int h = c.lineHeight(size) + 10;
  c.roundRect(SDL_Rect{x, y, w, h}, h / 2, bg);
  c.text(text, x + 12, y + 5, fg, size);
  return w;
}

void dotBadge(Canvas& c, int cx, int cy, int radius, SDL_Color bg, SDL_Color fg, const std::string& text,
              int size) {
  c.circle(cx, cy, radius, bg);
  int w = c.measure(text, size);
  c.text(text, cx - w / 2, cy - c.lineHeight(size) / 2, fg, size);
}

void button(Canvas& c, const SDL_Rect& r, const std::string& label, bool focus, int size) {
  c.roundRect(r, r.h / 2, focus ? theme::ACCENT_SOFT : theme::SURFACE2);
  if (focus) c.roundRectOutline(r, r.h / 2, 2, theme::ACCENT);
  int w = c.measure(label, size);
  c.text(label, r.x + (r.w - w) / 2, r.y + (r.h - c.lineHeight(size)) / 2,
         focus ? theme::ACCENT : theme::TEXT, size);
}

void radioRow(Canvas& c, const SDL_Rect& r, const std::string& label, const std::string& value,
              bool focus) {
  if (focus) c.roundRect(r, 10, theme::SURFACE2);
  c.text(label, r.x + 16, r.y + (r.h - c.lineHeight(24)) / 2, theme::TEXT, 24);
  c.textRight(value, r.x + r.w - 16, r.y + (r.h - c.lineHeight(24)) / 2, theme::TEXT_DIM, 24);
}

void divider(Canvas& c, int x0, int x1, int y) { c.hline(x0, x1, y, theme::LINE); }

std::string mmss(double sec) {
  if (sec < 0 || !std::isfinite(sec)) sec = 0;
  int s = static_cast<int>(sec + 0.5);
  char buf[32];
  snprintf(buf, sizeof(buf), "%d:%02d", s / 60, s % 60);
  return buf;
}

std::string humanCount(long long n) {
  char buf[48];
  if (n >= 100000000LL) {
    snprintf(buf, sizeof(buf), "%.1f亿", n / 100000000.0);
  } else if (n >= 10000LL) {
    snprintf(buf, sizeof(buf), "%.1f万", n / 10000.0);
  } else if (n >= 1000LL) {
    snprintf(buf, sizeof(buf), "%.1fk", n / 1000.0);
  } else {
    snprintf(buf, sizeof(buf), "%lld", n);
  }
  return buf;
}

}  // namespace kit
}  // namespace fq
