// bili-rg-ds-plus —— B 站数据接入：首页六栏、搜索、详情、评论、相关推荐、封面
#pragma once

#include <string>
#include <vector>
#include <memory>
#include <map>

#include "bili_api.h"
#include "core.h"
#include "mock.h"

namespace duo {

struct Comment {
  long long rpid = 0;
  int level = 0;
  std::string user;
  std::string avatar;
  std::string text;
  std::string time;
  long long like = 0;
  int replies = 0;
  std::map<std::string, std::string> emotes;  // [doge] -> 图片 URL
  std::vector<Comment> children;  // 楼中楼预览/已加载的回复
  bool expanded = false;
  bool subLoaded = false;
  bool subLoading = false;
  int subPage = 0;
};


struct DynImage {
  std::string url;
  int w = 16;
  int h = 9;
};

struct Dynamic {
  std::string id;
  std::string kind;       // 视频/图文/转发/直播/文章
  std::string user;
  std::string face;
  std::string time;
  std::string text;
  std::string bvid;
  std::string title;
  std::string cover;
  long long commentOid = 0;
  int commentType = 17;
  long long commentCount = 0;
  long long likeCount = 0;
  std::vector<DynImage> images;
  std::shared_ptr<Dynamic> orig;   // 转发动态里的原动态
};

struct PartInfo {
  std::string title;
  std::string bvid;
  long long cid = 0;
  long long epId = 0;     // 番剧/影视的 ep_id
  long long aid = 0;
  std::string cover;
  std::string badge;
  int duration = 0;
};

struct Detail {
  bool loading = false;
  bool loaded = false;
  std::string err;
  std::string desc;
  std::string title;
  std::string author;
  std::string cover;
  std::string meta;
  std::string face;
  std::string tname;
  long long mid = 0;
  long long pubdate = 0;
  long long play = 0;
  long long danmaku = 0;
  long long likeCount = 0;
  long long coinCount = 0;
  long long favCount = 0;
  long long aid = 0;
  long long cid = 0;
  long long seasonId = 0;
  long long epId = 0;
  bool pgc = false;          // 番剧 / 影视
  int pgcType = 0;           // 1 番剧，2 影视
  double score = 0;
  std::string statText;
  std::string newEp;
  int totalEp = 0;
  bool following = false;
  int duration = 0;
  int resumeSeconds = 0;   // B 站记录的上次播放位置，0 表示从头
  std::vector<PartInfo> parts;
  std::vector<Card> related;
  std::vector<Comment> comments;
  int commentTotal = 0;
  std::string commentErr;
  int pageIndex = 0;
};

struct Profile {
  bool logged = false;
  std::string name;
  std::string face;
  std::string sign;
  long long mid = 0;
  int level = 0;
  int following = 0;
  int follower = 0;
  long long likes = 0;
};

// 展示格式化
std::string fmtCount(long long v);
std::string fmtDuration(int sec);
std::string fmtDate(long long unixTime);

// 封面：URL 缩放到 480×270，落到 cache/covers/<hash>.<ext>
std::string coverLocalPath(const fq::Paths& p, const std::string& coverUrl);
std::string resizedCoverUrl(const std::string& coverUrl);
std::string coverVariantUrl(const std::string& coverUrl, int w, int h);
std::string coverVariantPath(const fq::Paths& p, const std::string& coverUrl, int w, int h);
bool downloadCoverVariant(const fq::Paths& p, const std::string& coverUrl, int w, int h,
                          std::string& localPath, std::string& err);
bool downloadCover(const fq::Paths& p, const std::string& coverUrl, std::string& localPath,
                   std::string& err);
// app.cpp 里沿用的旧名字
std::string coverCachePath(const fq::Paths& p, const std::string& coverUrl);
bool ensureCoverFile(const fq::Paths& p, const std::string& coverUrl, std::string& localPath,
                     std::string& err);

// tab: 0 推荐 1 热门 2 排行 3 番剧 4 影视 5 直播
// 首页 feed 的磁盘缓存：冷启动先显示上次内容，后台再刷新
bool loadFeedCache(const fq::Paths& paths, int tab, std::vector<Card>& out);
void saveFeedCache(const fq::Paths& paths, int tab, const std::vector<Card>& cards);

bool fetchFeed(const bili::Auth& a, int tab, std::vector<Card>& out, std::string& err,
               int page = 1);
bool searchVideos(const bili::Auth& a, const std::string& query, std::vector<Card>& out,
                  int& numResults, std::string& err, int page = 1);
bool searchUsers(const bili::Auth& a, const std::string& query, std::vector<Card>& out,
                 int& numResults, std::string& err, int page = 1);
bool searchPgc(const bili::Auth& a, const std::string& query, std::vector<Card>& out,
               int& numResults, std::string& err, int page = 1);
bool searchLives(const bili::Auth& a, const std::string& query, std::vector<Card>& out,
                 int& numResults, std::string& err, int page = 1);
bool fetchDetail(const bili::Auth& a, const Card& card, Detail& out, std::string& err);
bool fetchPgcDetail(const bili::Auth& a, long long seasonId, Detail& out, std::string& err);
bool fetchPgcDesc(const bili::Auth& a, long long seasonId, std::string& desc, std::string& err);
bool fetchComments(const bili::Auth& a, long long aid, std::vector<Comment>& out, int& total,
                   std::string& err);
bool fetchCommentsPage(const bili::Auth& a, int type, long long oid, int pn, int ps,
                       std::vector<Comment>& out, int& total, std::string& err);
bool fetchCommentsFor(const bili::Auth& a, int type, long long oid, std::vector<Comment>& out,
                      int& total, std::string& err);
bool fetchDynamics(const bili::Auth& a, std::vector<Dynamic>& out, std::string& err,
                   int page = 1, long long offset = 0, long long* nextOffset = nullptr,
                   bool* hasMore = nullptr);
bool fetchSubReplies(const bili::Auth& a, long long aid, long long root,
                     std::vector<Comment>& out, std::string& err, int pn = 1, int ps = 20);
bool fetchSubRepliesFor(const bili::Auth& a, int type, long long oid, long long root,
                        std::vector<Comment>& out, std::string& err, int pn = 1, int ps = 20);
bool fetchRelated(const bili::Auth& a, const std::string& bvid, std::vector<Card>& out,
                  std::string& err);
bool fetchNav(const bili::Auth& a, Profile& out, std::string& err);
bool fetchHistory(const bili::Auth& a, std::vector<Card>& out, std::string& err,
                  long long maxCursor = 0, long long viewAt = 0,
                  long long* nextMax = nullptr, long long* nextViewAt = nullptr,
                  bool* hasMore = nullptr);

// 上次播放进度（player/v2 的 last_play_time，毫秒）与心跳上报
int fetchResume(const bili::Auth& a, const std::string& bvid, long long cid);
bool reportProgress(const bili::Auth& a, long long aid, long long cid, const std::string& bvid,
                    int playedSec, int durationSec, std::string& err);
bool fetchFavorites(const bili::Auth& a, std::vector<Card>& out, std::string& err,
                    int page = 1);


// ---------------------------------------------------------------- 播放页互动
struct Interaction {
  bool loaded = false;
  bool following = false;   // 是否已关注 UP 主
  bool like = false;        // 是否已点赞
  bool favorite = false;    // 是否已收藏
  int coin = 0;             // 已投币数 0..2
  bool loading = false;
  std::string err;
};

bool fetchArchiveRelation(const bili::Auth&, const std::string& bvid, bool& like, int& coin,
                          bool& favorite, std::string& err);
bool fetchUserRelation(const bili::Auth&, long long mid, bool& following, std::string& err);
bool modifyFollow(const bili::Auth&, long long mid, bool follow, std::string& err);
bool modifyLike(const bili::Auth&, const std::string& bvid, bool like, std::string& err);
bool addCoin(const bili::Auth&, const std::string& bvid, int multiply, std::string& err);
bool modifyFavorite(const bili::Auth&, long long aid, bool add, std::string& err);

}  // namespace duo
