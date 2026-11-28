// danmaku.h —— B 站弹幕拉取 + 生成 mpv 可用的 ASS 字幕
#pragma once

#include <string>
#include <vector>

namespace duo {

struct DanmakuItem {
  double t = 0;      // 出现时间（秒）
  int mode = 1;      // 1-3 滚动，4 底部，5 顶部
  int color = 0xFFFFFF;
  int size = 25;
  std::string text;
};

// 拉取 comment.bilibili.com/<cid>.xml（deflate 压缩），失败返回 false。
bool fetchDanmaku(long long cid, std::vector<DanmakuItem>& out, std::string& err);

// 生成 1920×1080 的 ASS 文件（滚动/顶部/底部），areaPercent=从屏幕顶部算起的显示区域。
bool writeDanmakuAss(const std::string& path, const std::vector<DanmakuItem>& items,
                     int areaPercent, std::string& err);

}  // namespace duo
