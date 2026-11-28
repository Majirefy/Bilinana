// bili_music —— 通用绘制组件：图标 / 进度条 / 列表行 / 标签
#pragma once

#include <string>

#include "ui.h"

namespace fq {
namespace kit {

// ---------------------------------------------------------------- 图标
// 全部用几何图形绘制，不依赖图片资源；size 为图标外接方框边长
void iconPlay(Canvas& c, int cx, int cy, int size, SDL_Color col);
void iconPause(Canvas& c, int cx, int cy, int size, SDL_Color col);
void iconNext(Canvas& c, int cx, int cy, int size, SDL_Color col);
void iconPrev(Canvas& c, int cx, int cy, int size, SDL_Color col);
void iconHeart(Canvas& c, int cx, int cy, int size, SDL_Color col, bool filled);
void iconSearch(Canvas& c, int cx, int cy, int size, SDL_Color col);
void iconLibrary(Canvas& c, int cx, int cy, int size, SDL_Color col);
void iconSettings(Canvas& c, int cx, int cy, int size, SDL_Color col);
void iconUser(Canvas& c, int cx, int cy, int size, SDL_Color col);
void iconDisc(Canvas& c, int cx, int cy, int size, SDL_Color col);
void iconVolume(Canvas& c, int cx, int cy, int size, SDL_Color col);
void iconBack(Canvas& c, int cx, int cy, int size, SDL_Color col);
void iconWifi(Canvas& c, int cx, int cy, int size, SDL_Color col);

// ---------------------------------------------------------------- 控件
// 进度条（轨道 + 已播放 + 圆点），h 建议 6
void progress(Canvas& c, const SDL_Rect& r, double ratio, SDL_Color fg, SDL_Color bg);
// 胶囊标签；返回占用宽度
int chip(Canvas& c, int x, int y, const std::string& text, SDL_Color bg, SDL_Color fg, int size);
// 圆形徽标（数字/字母）
void dotBadge(Canvas& c, int cx, int cy, int radius, SDL_Color bg, SDL_Color fg,
              const std::string& text, int size);
// 按钮：居中文字，focus 时描边
void button(Canvas& c, const SDL_Rect& r, const std::string& label, bool focus, int size);
// 单选行
void radioRow(Canvas& c, const SDL_Rect& r, const std::string& label, const std::string& value,
              bool focus);
// 细分割线
void divider(Canvas& c, int x0, int x1, int y);
// 时间 00:00
std::string mmss(double sec);
// 播放量 1.2万 / 3.4亿
std::string humanCount(long long n);
}  // namespace kit
}  // namespace fq
