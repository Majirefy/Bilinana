// bili_music —— 领域模型：曲目 / 播放队列
#pragma once

#include <string>
#include <vector>

namespace fq {

// 合集 / 多 P 稿件里的一个条目
struct Chapter {
  std::string bvid;   // 合集（ugc_season）里每个条目是独立稿件；多 P 时同 bvid
  long long cid = 0;
  int page = 0;             // 分 P 序号（1-based），合集条目为 0
  std::string title;        // 条目完整标题（合集 arc.title / 单 P 的 part）
  std::string part;         // 下屏显示用的短名（合集条目名 / 分 P 名）
  int duration = 0;
};

// 一首"歌"：B 站稿件的一个分 P（音乐区多数只有一个 P）。
struct Track {
  std::string bvid;
  long long cid = 0;
  std::string title;
  std::string author;
  std::string cover;   // 封面 URL
  std::string desc;
  std::string part;    // 多 P 稿件里实际播放的音频名（pages[0].part），空则用 title
  std::string audio;   // 规范化后的音频名（cleanTitle 提取 / part），下屏标题优先用它
  std::vector<Chapter> chapters;  // 合集 / 多 P 的全部条目（空表示单 P）
  int chapterIndex = -1;          // 当前播放的条目下标（0-based），-1 表示非合集
  int duration = 0;    // 秒
  long long play = 0;  // 播放量
  long long danmaku = 0;
  long long likeCount = 0;
  long long coinCount = 0;
  long long favCount = 0;
  long long pubdate = 0;
  long long mid = 0;
  long long aid = 0;
  std::string face;
  std::string tname;
  bool valid() const { return !bvid.empty() && !title.empty(); }
};

// 下屏与播放条显示用：合集/多 P 时显示当前条目名，否则优先音频名，最后原始标题
inline std::string displayName(const Track& t) {
  if (t.chapterIndex >= 0) {
    if (!t.part.empty()) return t.part;
    size_t i = static_cast<size_t>(t.chapterIndex);
    if (i < t.chapters.size() && !t.chapters[i].title.empty()) return t.chapters[i].title;
  }
  if (!t.audio.empty()) return t.audio;
  if (!t.part.empty()) return t.part;
  return t.title;
}

// 播放队列：当前曲目 + 顺序
struct PlayQueue {
  std::vector<Track> items;
  int index = -1;

  bool empty() const { return items.empty(); }
  int size() const { return static_cast<int>(items.size()); }
  const Track* current() const {
    if (index < 0 || index >= size()) return nullptr;
    return &items[static_cast<size_t>(index)];
  }
  void set(const std::vector<Track>& list, int at) {
    items = list;
    index = (at >= 0 && at < size()) ? at : (list.empty() ? -1 : 0);
  }
  bool next() {
    if (items.empty()) return false;
    index = (index + 1) % size();
    return true;
  }
  bool prev() {
    if (items.empty()) return false;
    index = (index - 1 + size()) % size();
    return true;
  }
};

}  // namespace fq
