// bili-rg-sd-plus —— 壳阶段的演示数据（后续替换为 B 站接口）
#pragma once

#include <string>
#include <vector>

namespace duo {

struct Card {
  std::string title;
  std::string up;
  std::string meta;   // 播放量 / 弹幕数 / 在线人数
  std::string dur;    // 03:24 或 LIVE
  int seed = 0;       // 封面渐变种子
  int tab = 0;        // 所属首页 tab
  bool live = false;
  std::string desc;

  // 真实数据字段（壳阶段为空）
  std::string bvid;
  std::string cover;      // 原始封面 URL
  long long aid = 0;
  long long cid = 0;
  long long mid = 0;
  long long play = 0;
  long long danmaku = 0;
  int durationSec = 0;
  long long pubdate = 0;
  bool pgc = false;
  std::string face;    // UP 头像
  std::string tname;   // 分区名
  long long seasonId = 0;
  long long roomId = 0;
};

const std::vector<std::string>& homeTabs();
std::vector<Card> mockFeed(int tab);
std::vector<Card> historyFeed();
std::vector<Card> favoriteFeed();
std::vector<Card> mockSearchFeed(const std::string& q);
const std::vector<std::string>& hotWords();
const std::vector<std::string>& searchHistory();

}  // namespace duo
