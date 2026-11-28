// bili_music —— B 站 Web 接口（搜索 / 排行 / 详情 / 音源 / 字幕）+ 歌词匹配
//
// 不依赖任何外部服务：自己的 HTTPS 客户端（http.h），cookie 只保存在本地。
#pragma once

#include <string>
#include <vector>

#include "core.h"
#include "model.h"

namespace bili {

using namespace fq;  // Paths / Json / Track 等基础类型

// 登录态与设备指纹（data/session.ini）
struct Auth {
  std::string buvid3;
  std::string buvid4;
  std::string sessdata;   // 登录后才有
  std::string refresh;    // refresh_token
  std::string csrf;       // bili_jct
  std::string mid;
  std::string uname;
  std::string avatar;

  bool logged() const { return !sessdata.empty(); }
  bool hasBuvid() const { return !buvid3.empty(); }
  std::string cookieHeader() const;
  void load(const Paths& p);
  void save(const Paths& p) const;
};

struct LyricLine {
  double from = 0;
  double to = 0;
  std::string text;
};

struct SubtitleChoice {
  std::string lan;
  std::string label;
  std::string url;
};

// 初始化：设置 UA、CA 路径
void init(const Paths& p);

// ---------------------------------------------------------------- 设备指纹
// 没有 buvid3 时自动申请（finger/spi + 首页 cookie）
bool ensureBuvid(Auth& a, std::string* err);

// ---------------------------------------------------------------- 内容
bool search(const Auth& a, const std::string& keyword, int page, std::vector<Track>& out,
            int& numResults, std::string* err);

// 音乐区排行（rid=3）
bool ranking(const Auth& a, int rid, std::vector<Track>& out, std::string* err);

// 搜索联想
bool suggest(const std::string& keyword, std::vector<std::string>& out, std::string* err);

// 详情（补 cid / 时长 / UP 主 mid）
bool videoDetail(const Auth& a, const std::string& bvid, Track& out, std::string* err, int timeoutSec = 15);
bool videoTags(const Auth& a, const std::string& bvid, std::vector<std::string>& out, std::string* err);

struct CardMeta {
  std::string desc;
  std::vector<std::string> tags;
};
// 一次请求拿到简介和标签（/x/web-interface/view/detail）
bool fetchCardMeta(const Auth& a, const std::string& bvid, CardMeta& out, std::string* err);

struct AudioStream {
  std::string url;
  std::string backup;
  std::string mime;
  int id = 0;
  long long bandwidth = 0;
};
// qualityPref: 0 自动（flac→192k→132k→64k）1 高 2 中 3 低
bool playUrl(const Auth& a, const std::string& bvid, long long cid, int qualityPref,
             AudioStream& out, std::string* err);

bool subtitles(const Auth& a, const std::string& bvid, long long cid,
               std::vector<SubtitleChoice>& out, std::string* err);

// 任意文本下载（字幕 JSON 等，带 Referer）
bool fetchText(const std::string& url, std::string& out, std::string* err);

// ---------------------------------------------------------------- 歌词
// 先试 B 站字幕，失败再用 lrclib 匹配；返回来源描述
bool loadLyrics(const Auth& a, const Track& t, std::vector<LyricLine>& out, std::string* source,
                std::string* err);

std::vector<LyricLine> parseLrc(const std::string& text);
std::vector<LyricLine> parseBiliSubtitle(const std::string& jsonText);

// 从 B 站标题里猜歌名和歌手
std::string cleanTitle(const std::string& title, std::string* artistOut);

// ---------------------------------------------------------------- 扫码登录
struct QrLogin {
  std::string url;  // 二维码内容
  std::string key;  // qrcode_key
};
bool qrStart(QrLogin& out, std::string* err);
// 返回：0 等待扫码 / 1 已扫码待确认 / 2 登录成功 / 3 二维码失效 / -1 网络错误
int qrPoll(const QrLogin& q, Auth& a, std::string* err);

}  // namespace bili
