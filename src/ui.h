// bili_music —— 绘制层：主题色 / 文本排版与缓存 / 圆角与图标 / 封面图
#pragma once

#include <SDL.h>
#include <SDL_ttf.h>

#include <deque>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "core.h"

namespace fq {

namespace theme {
constexpr SDL_Color BG{0x0B, 0x0B, 0x0E, 255};
constexpr SDL_Color SURFACE{0x14, 0x14, 0x18, 255};
constexpr SDL_Color SURFACE2{0x1C, 0x1C, 0x22, 255};
constexpr SDL_Color SURFACE3{0x26, 0x26, 0x2E, 255};
constexpr SDL_Color ACCENT{0xFB, 0x72, 0x99, 255};
constexpr SDL_Color ACCENT_SOFT{0x3A, 0x1F, 0x2A, 255};
constexpr SDL_Color CORAL{0xFB, 0x72, 0x99, 255};
constexpr SDL_Color TEXT{0xF5, 0xF5, 0xF7, 255};
constexpr SDL_Color TEXT_DIM{0xA9, 0xA9, 0xB4, 255};
constexpr SDL_Color TEXT_FAINT{0x73, 0x73, 0x7F, 255};
constexpr SDL_Color LINE{0x2E, 0x2E, 0x38, 255};
constexpr SDL_Color OK{0x4C, 0xC3, 0x8A, 255};
constexpr SDL_Color BLUE{0x00, 0xA1, 0xD6, 255};
constexpr SDL_Color WARN{0xF0, 0xA6, 0x3C, 255};
constexpr SDL_Color ERR{0xFF, 0x6B, 0x6B, 255};
SDL_Color withAlpha(SDL_Color c, int a);
SDL_Color mix(SDL_Color a, SDL_Color b, float t);
}  // namespace theme

// 阅读背景色板（设置里切换）
struct ReaderTheme {
  const char* name;
  SDL_Color bg;
  SDL_Color text;
  SDL_Color dim;
};
constexpr int kReaderThemeCount = 5;
const ReaderTheme& readerTheme(int index);

class Canvas {
 public:
  Canvas(SDL_Renderer* r, const Paths& paths);
  ~Canvas();

  bool loadFont(const std::string& path, int fallbackSize = 26);
  bool hasFont() const { return !fonts_.empty(); }

  TTF_Font* fontAt(int size);
  int lineHeight(int size);
  int textHeight(int size);
  int measure(const std::string& utf8, int size);
  int textWidth(const std::string& utf8, int size) { return measure(utf8, size); }

  // 单行文本
  void text(const std::string& utf8, int x, int y, SDL_Color c, int size);
  void textCenter(const std::string& utf8, int cx, int y, SDL_Color c, int size);
  void textRight(const std::string& utf8, int right, int y, SDL_Color c, int size);
  // 单行 + 超宽省略号，返回实际宽度
  int textEllipsis(const std::string& utf8, int x, int y, int maxW, SDL_Color c, int size);

  // 段落：按宽度折行，返回占用高度；maxLines<=0 表示不限
  std::vector<std::string> wrap(const std::string& utf8, int maxW, int size);
  int paragraph(const std::string& utf8, int x, int y, int maxW, int lineH, SDL_Color c, int size,
                int maxLines = -1);

  // 图元
  void fill(SDL_Color c);
  void rect(const SDL_Rect& r, SDL_Color c);
  void rectOutline(const SDL_Rect& r, int thick, SDL_Color c);
  void roundRect(const SDL_Rect& r, int radius, SDL_Color c);
  void roundRectOutline(const SDL_Rect& r, int radius, int thick, SDL_Color c);
  void roundRectTop(const SDL_Rect& r, int radius, SDL_Color c);
  void hline(int x0, int x1, int y, SDL_Color c);
  void vline(int x, int y0, int y1, SDL_Color c);
  void circle(int cx, int cy, int radius, SDL_Color c);
  void circleOutline(int cx, int cy, int radius, int thick, SDL_Color c);
  void triangle(int x0, int y0, int x1, int y1, int x2, int y2, SDL_Color c);
  void line(int x0, int y0, int x1, int y1, int thick, SDL_Color c);

  // 阴影（简单：多层半透明圆角）
  void shadow(const SDL_Rect& r, int radius, int spread, int alpha);

  // 垂直线性渐变（顶部色 → 底部色），用于 hero 卡与歌词遮罩
  void gradientV(const SDL_Rect& r, SDL_Color top, SDL_Color bottom);
  // Top corners rounded, bottom square (card thumbnails).
  void gradientVTop(const SDL_Rect& r, int radius, SDL_Color top, SDL_Color bottom);
  // 从中心向外渐隐的遮罩（下屏歌词上下边缘）
  void fadeEdges(const SDL_Rect& r, int topH, int botH, SDL_Color base);

  // 图片
  SDL_Texture* image(const std::string& filePath, const std::string& cacheKey,
                     int maxSide = 420);
  SDL_Texture* imageRounded(const std::string& filePath, const std::string& cacheKey,
                            int maxSide, int radius, float cropAspect = 0.0f,
                            bool topOnly = false);
  void drawImage(SDL_Texture* tex, const SDL_Rect& dst);
  void drawImageTint(SDL_Texture* tex, const SDL_Rect& dst, SDL_Color tint);
  void drawImageCover(SDL_Texture* tex, const SDL_Rect& dst);
  void drawImageRotated(SDL_Texture* tex, const SDL_Rect& dst, double angle);
  void drawImageCoverBlurred(SDL_Texture* tex, const SDL_Rect& dst, int alpha);
  void drawImageCoverAlpha(SDL_Texture* tex, const SDL_Rect& dst, int alpha);
  // 无封面时的占位（书名首字 + 渐变底）
  void coverPlaceholder(const SDL_Rect& dst, const std::string& title);

  void setClip(const SDL_Rect& r);
  void clearClip();

  // 静态图层缓存：键盘、热搜榜这类"画一次就不变"的内容烘焙进一张纹理，
  // 之后每帧只做一次 blit，省掉几百次圆角填充。
  // 用法：beginCache(w,h) → 正常调用绘图 → endCache() → drawCache(x,y)
  void beginCache(int w, int h);
  void endCache();
  void drawCache(int x, int y);
  void drawCacheOpaque(int x, int y);
  // 把缓存纹理绕 (cx,cy) 旋转 angle 度后绘制（竖屏直播评论用）
  void drawCacheRotated(int cx, int cy, double angle);
  bool cacheReady() const { return cache_ != nullptr; }
  bool cacheMatches(int w, int h) const { return cache_ && cacheW_ == w && cacheH_ == h; }
  SDL_Texture* cacheTexture() const { return cache_; }
  void dropCache();

  SDL_Renderer* renderer() const { return ren_; }

 private:
  SDL_Texture* renderText(const std::string& utf8, int size, SDL_Color c);
  void evictTextures();
  void evictImages();
  void scanEmoji();
  SDL_Texture* emojiTexture(const std::string& key);
  int emojiPx(int size) const { return size + 3; }
  // 把字符串拆成「文本段 / emoji 段」；load=true 时才真正解码 emoji 纹理
  std::vector<std::pair<bool, std::string>> splitEmoji(const std::string& utf8, bool load);

  SDL_Renderer* ren_ = nullptr;
  SDL_Texture* cache_ = nullptr;
  int cacheW_ = 0;
  int cacheH_ = 0;
  SDL_Texture* cachePrevTarget_ = nullptr;
  Paths paths_;
  std::string fontPath_;
  std::unordered_map<int, TTF_Font*> fonts_;
  struct TextKey {
    std::string s;
    int size;
    uint32_t color;
    bool operator==(const TextKey& o) const {
      return size == o.size && color == o.color && s == o.s;
    }
  };
  struct TextKeyHash {
    size_t operator()(const TextKey& k) const {
      return std::hash<std::string>()(k.s) ^ (static_cast<size_t>(k.size) << 1) ^
             (static_cast<size_t>(k.color) << 17);
    }
  };
  std::unordered_map<TextKey, SDL_Texture*, TextKeyHash> textCache_;
  std::unordered_map<std::string, int> measureCache_;
  std::deque<TextKey> textOrder_;
  std::unordered_map<std::string, SDL_Texture*> imageCache_;
  std::deque<std::string> imageOrder_;  // 图片 LRU：封面无限缓存会在 1GB 掌机上 OOM
  bool emojiScanned_ = false;
  std::unordered_set<std::string> emojiKeys_;
  std::unordered_map<std::string, SDL_Texture*> emojiCache_;
  std::deque<std::string> emojiOrder_;
};

}  // namespace fq
