// bili-rg-ds-plus —— B 站数据接入实现
#include "data.h"

#include <fstream>

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cctype>
#include <ctime>
#include <ctime>

#include "http.h"

namespace duo {

using namespace fq;
using bili::Auth;

int fetchResume(const Auth& a, const std::string& bvid, long long cid);
bool reportProgress(const Auth& a, long long aid, long long cid, const std::string& bvid,
                    int playedSec, int durationSec, std::string& err);

namespace {

const char* kApi = "https://api.bilibili.com";
const char* kWeb = "https://www.bilibili.com/";
const char* kLive = "https://api.live.bilibili.com";

std::string httpsUrl(std::string u) {
  if (u.rfind("//", 0) == 0) return "https:" + u;
  if (u.rfind("http://", 0) == 0) return "https://" + u.substr(7);
  return u;
}

std::string stripHtml(const std::string& s) {
  std::string o;
  for (size_t i = 0; i < s.size();) {
    if (s[i] == '<') {
      size_t e = s.find('>', i);
      if (e == std::string::npos) break;
      i = e + 1;
    } else {
      o.push_back(s[i++]);
    }
  }
  o = replaceAll(o, "&amp;", "&");
  o = replaceAll(o, "&quot;", "\"");
  o = replaceAll(o, "&#39;", "'");
  o = replaceAll(o, "&lt;", "<");
  o = replaceAll(o, "&gt;", ">");
  o = replaceAll(o, "&nbsp;", " ");
  return trim(toSimplified(normalizeSymbols(o)));
}

std::string jstr(const Json& j, const char* k) {
  const Json* p = j.get(k);
  return p ? p->strRaw() : "";
}
long long jll(const Json& j, const char* k) {
  const Json* p = j.get(k);
  return p ? static_cast<long long>(p->num) : 0;
}
double jnum(const Json& j, const char* k) {
  const Json* p = j.get(k);
  return p ? p->num : 0;
}

bool httpJson(const Auth& a, const std::string& url, Json& out, std::string& err,
              int* outCode = nullptr, std::string* rawBody = nullptr) {
  std::string headers = "Referer: https://www.bilibili.com/\r\n";
  headers += "Accept: application/json, text/plain, */*\r\n";
  std::string ck = a.cookieHeader();
  if (!ck.empty()) headers += "Cookie: " + ck + "\r\n";
  HttpResult r;
  std::string e;
  if (!builtinFetch(url, headers, 20, r, &e)) {
    err = e.empty() ? "网络连接失败" : e;
    return false;
  }
  if (rawBody) *rawBody = r.body;
  if (!jsonParse(r.body, out)) {
    err = "接口返回无法解析（HTTP " + std::to_string(r.status) + "）";
    return false;
  }
  int code = static_cast<int>(out.numOf("code", 0));
  if (outCode) *outCode = code;
  if (code != 0) {
    std::string msg = out.strOf("message");
    if (msg.empty()) msg = out.strOf("msg");
    err = msg.empty() ? ("接口错误 " + std::to_string(code)) : msg;
    fq::logWarn("api code=%d msg=%s url=%s", code, err.c_str(), url.c_str());
    return false;
  }
  return true;
}

std::string ownerOf(const Json& it) {
  const Json* o = it.get("owner");
  if (o) {
    std::string n = jstr(*o, "name");
    if (!n.empty()) return n;
  }
  std::string n = jstr(it, "author");
  if (!n.empty()) return n;
  return jstr(it, "uname");
}

long long statOf(const Json& it, const char* key) {
  const Json* s = it.get("stat");
  if (s) {
    const Json* v = s->get(key);
    if (v) return static_cast<long long>(v->num);
  }
  return jll(it, key);
}

Card videoCard(const Json& it, int tab) {
  Card c;
  c.bvid = jstr(it, "bvid");
  c.aid = jll(it, "aid");
  c.cid = jll(it, "cid");
  c.title = stripHtml(jstr(it, "title"));
  c.up = stripHtml(ownerOf(it));
  if (const Json* own = it.get("owner")) c.face = jstr(*own, "face");
  c.tname = jstr(it, "tname");
  c.cover = httpsUrl(jstr(it, "pic"));
  c.desc = stripHtml(jstr(it, "desc"));
  c.play = statOf(it, "view");
  c.danmaku = statOf(it, "danmaku");
  c.durationSec = static_cast<int>(jnum(it, "duration"));
  c.pubdate = jll(it, "pubdate");
  c.tab = tab;
  c.dur = fmtDuration(c.durationSec);
  c.meta = fmtCount(c.play) + "播放";
  unsigned h = 2166136261u;
  for (unsigned char ch : c.bvid) h = (h ^ ch) * 16777619u;
  c.seed = static_cast<int>(h % 360);
  return c;
}

bool isVideoItem(const Json& it) {
  std::string gotoType = jstr(it, "goto");
  if (!gotoType.empty() && gotoType != "av" && gotoType != "video") return false;
  return !jstr(it, "bvid").empty();
}

std::string seasonCardMeta(const Json& it, int tab) {
  std::string score = jstr(it, "score");
  if (score.empty()) {
    const Json* s = it.get("score");
    if (s && s->type == Json::NUM) score = formatNumber(s->num, 1);
  }
  std::string idx = stripHtml(jstr(it, "index_show"));
  if (!score.empty() && score != "0.0") return "评分 " + score + (idx.empty() ? "" : " · " + idx);
  if (!idx.empty()) return idx;
  return tab == 3 ? "番剧" : "影视";
}

}  // namespace

std::string fmtCount(long long v) {
  if (v < 0) v = 0;
  char buf[64];
  if (v >= 100000000LL) {
    snprintf(buf, sizeof buf, "%.1f亿", static_cast<double>(v) / 1e8);
  } else if (v >= 10000LL) {
    snprintf(buf, sizeof buf, "%.1f万", static_cast<double>(v) / 1e4);
  } else {
    snprintf(buf, sizeof buf, "%lld", v);
  }
  std::string s(buf);
  if (s.size() > 2 && s.compare(s.size() - 3, 3, ".0万") == 0) s.replace(s.size() - 3, 3, "万");
  if (s.size() > 3 && s.compare(s.size() - 4, 4, ".0亿") == 0) s.replace(s.size() - 4, 4, "亿");
  return s;
}

std::string fmtDuration(int sec) {
  if (sec <= 0) return "00:00";
  int h = sec / 3600, m = (sec % 3600) / 60, s = sec % 60;
  char buf[32];
  if (h > 0) snprintf(buf, sizeof buf, "%d:%02d:%02d", h, m, s);
  else snprintf(buf, sizeof buf, "%02d:%02d", m, s);
  return buf;
}

std::string fmtDate(long long t) {
  if (t <= 0) return "";
  time_t tt = static_cast<time_t>(t);
  struct tm tmv;
  localtime_r(&tt, &tmv);
  char buf[32];
  snprintf(buf, sizeof buf, "%02d-%02d", tmv.tm_mon + 1, tmv.tm_mday);
  return buf;
}

std::string coverVariantUrl(const std::string& coverUrl, int w, int h) {
  if (coverUrl.empty()) return "";
  std::string u = httpsUrl(coverUrl);
  size_t q = u.find('?');
  if (q != std::string::npos) u.resize(q);
  size_t at = u.find('@');
  if (at != std::string::npos) u.resize(at);
  std::string ext = "jpg";
  size_t dot = u.rfind('.');
  size_t slash = u.rfind('/');
  if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) {
    std::string e = lowerAscii(u.substr(dot + 1));
    if (e == "png") ext = "png";
    else if (e == "jpeg" || e == "jpg") ext = "jpg";
  }
  return u + "@" + std::to_string(w) + "w_" + std::to_string(h) + "h_1c." + ext;
}

std::string resizedCoverUrl(const std::string& coverUrl) {
  return coverVariantUrl(coverUrl, 480, 270);
}

std::string coverVariantPath(const Paths& p, const std::string& coverUrl, int w, int h) {
  if (coverUrl.empty()) return "";
  std::string key = coverVariantUrl(coverUrl, w, h);
  unsigned long long hash = 1469598103934665603ULL;
  for (unsigned char ch : key) hash = (hash ^ ch) * 1099511628211ULL;
  char name[32];
  snprintf(name, sizeof name, "%016llx", hash);
  std::string ext = key.size() > 4 && key.compare(key.size() - 4, 4, ".png") == 0 ? ".png" : ".jpg";
  return p.cache + "/covers/" + name + ext;
}

std::string coverLocalPath(const Paths& p, const std::string& coverUrl) {
  return coverVariantPath(p, coverUrl, 480, 270);
}

std::string coverCachePath(const Paths& p, const std::string& coverUrl) {
  return coverLocalPath(p, coverUrl);
}

bool downloadCoverVariant(const Paths& p, const std::string& coverUrl, int w, int h,
                          std::string& localPath, std::string& err) {
  localPath = coverVariantPath(p, coverUrl, w, h);
  if (localPath.empty()) {
    err = "没有封面地址";
    return false;
  }
  struct stat st;
  if (stat(localPath.c_str(), &st) == 0 && st.st_size > 512) return true;
  std::string dir = p.cache + "/covers";
  ::mkdir(dir.c_str(), 0755);
  std::string url = coverVariantUrl(coverUrl, w, h);
  std::string tmp = localPath + ".part";
  if (!builtinDownload(url, tmp, 30, &err)) {
    ::unlink(tmp.c_str());
    return false;
  }
  if (::rename(tmp.c_str(), localPath.c_str()) != 0) {
    ::unlink(tmp.c_str());
    err = "封面写入失败";
    return false;
  }
  return true;
}

bool downloadCover(const Paths& p, const std::string& coverUrl, std::string& localPath,
                   std::string& err) {
  return downloadCoverVariant(p, coverUrl, 480, 270, localPath, err);
}

bool ensureCoverFile(const Paths& p, const std::string& coverUrl, std::string& localPath,
                     std::string& err) {
  return downloadCover(p, coverUrl, localPath, err);
}


namespace {
std::string cleanField(std::string s) {
  for (char& c : s) {
    if (c == '\t' || c == '\n' || c == '\r') c = ' ';
  }
  return s;
}
std::vector<std::string> splitTab(const std::string& line) {
  std::vector<std::string> out;
  size_t start = 0;
  while (true) {
    size_t p = line.find('\t', start);
    if (p == std::string::npos) { out.push_back(line.substr(start)); break; }
    out.push_back(line.substr(start, p - start));
    start = p + 1;
  }
  return out;
}
std::string feedCachePath(const fq::Paths& paths, int tab) {
  return paths.cache + "/feed_" + std::to_string(tab) + "_v1.tsv";
}
}  // namespace

bool loadFeedCache(const fq::Paths& paths, int tab, std::vector<Card>& out) {
  out.clear();
  std::ifstream f(feedCachePath(paths, tab));
  if (!f) return false;
  std::string line;
  while (std::getline(f, line)) {
    if (line.empty()) continue;
    auto v = splitTab(line);
    if (v.size() < 21) continue;
    Card c;
    c.bvid = v[0]; c.aid = atoll(v[1].c_str()); c.cid = atoll(v[2].c_str());
    c.mid = atoll(v[3].c_str()); c.title = v[4]; c.up = v[5]; c.cover = v[6];
    c.desc = v[7]; c.dur = v[8]; c.meta = v[9]; c.tname = v[10]; c.face = v[11];
    c.play = atoll(v[12].c_str()); c.danmaku = atoll(v[13].c_str());
    c.durationSec = atoi(v[14].c_str()); c.pubdate = atoll(v[15].c_str());
    c.pgc = v[16] == "1"; c.seasonId = atoll(v[17].c_str()); c.roomId = atoll(v[18].c_str());
    c.live = v[19] == "1"; c.tab = tab; c.seed = atoi(v[20].c_str());
    out.push_back(std::move(c));
  }
  return !out.empty();
}

void saveFeedCache(const fq::Paths& paths, int tab, const std::vector<Card>& cards) {
  std::ofstream f(feedCachePath(paths, tab), std::ios::trunc);
  if (!f) return;
  for (const Card& c : cards) {
    f << cleanField(c.bvid) << '\t' << c.aid << '\t' << c.cid << '\t' << c.mid << '\t'
      << cleanField(c.title) << '\t' << cleanField(c.up) << '\t' << cleanField(c.cover) << '\t'
      << cleanField(c.desc) << '\t' << cleanField(c.dur) << '\t' << cleanField(c.meta) << '\t'
      << cleanField(c.tname) << '\t' << cleanField(c.face) << '\t' << c.play << '\t'
      << c.danmaku << '\t' << c.durationSec << '\t' << c.pubdate << '\t' << (c.pgc ? 1 : 0)
      << '\t' << c.seasonId << '\t' << c.roomId << '\t' << (c.live ? 1 : 0) << '\t'
      << c.seed << '\n';
  }
}

bool fetchFeed(const Auth& a, int tab, std::vector<Card>& out, std::string& err, int page) {
  out.clear();
  if (page < 1) page = 1;
  Json j;
  auto parseList = [&](const Json& doc, const char* key, int tabNo) -> bool {
    const Json* d = doc.get("data");
    const Json* arr = d ? d->get(key) : nullptr;
    if (!arr || !arr->isArr()) return false;
    for (const Json& it : arr->arr) {
      if (!isVideoItem(it)) continue;
      out.push_back(videoCard(it, tabNo));
    }
    return !out.empty();
  };
  if (tab == 0 && page == 1) {
    std::string url = std::string(kApi) +
                      "/x/web-interface/index/top/rcmd?ps=12&fresh_type=4&version=1&feed_version=V8"
                      "&web_location=1430654&y_num=5&brush=0&homepage_ver=1";
    if (!httpJson(a, url, j, err) || !parseList(j, "item", tab)) {
      // 推荐接口会按 IP/风控返回 -400/-352，失败后退到热门
      out.clear();
      std::string e2;
      Json j2;
      std::string url2 = std::string(kApi) + "/x/web-interface/popular?pn=1&ps=18";
      if (httpJson(a, url2, j2, e2) && parseList(j2, "list", tab)) {
        err.clear();
        return true;
      }
      if (err.empty()) err = e2.empty() ? "推荐接口没有返回内容" : e2;
      return false;
    }
  } else if (tab == 0) {
    std::string url = std::string(kApi) + "/x/web-interface/popular?pn=" +
                      std::to_string(page) + "&ps=18";
    if (!httpJson(a, url, j, err)) return false;
    if (!parseList(j, "list", tab)) {
      err = "热门接口没有返回内容";
      return false;
    }
  } else if (tab == 1 || tab == 2) {
    std::string url = tab == 1 ? std::string(kApi) + "/x/web-interface/popular?pn=" +
                                      std::to_string(page) + "&ps=18"
                               : std::string(kApi) + "/x/web-interface/ranking/v2?rid=0&type=all";
    if (!httpJson(a, url, j, err)) return false;
    if (!parseList(j, "list", tab)) {
      err = "列表接口没有返回内容";
      return false;
    }
  } else if (tab == 3 || tab == 4) {
    int seasonType = tab == 3 ? 1 : 2;
    std::string url = std::string(kApi) +
                      "/pgc/season/index/result?st=" + std::to_string(seasonType) +
                      "&order=3&season_version=-1&spoken_language_type=-1&area=-1&is_finish=-1"
                      "&copyright=-1&season_status=-1&season_month=-1&year=-1&style_id=-1"
                      "&sort=0&page=" + std::to_string(page) + "&season_type=" + std::to_string(seasonType) +
                      "&pagesize=18&type=1";
    if (!httpJson(a, url, j, err)) return false;
    const Json* d = j.get("data");
    const Json* arr = d ? d->get("list") : nullptr;
    if (!arr || !arr->isArr()) {
      err = "番剧接口没有返回内容";
      return false;
    }
    for (const Json& it : arr->arr) {
      Card c;
      c.title = stripHtml(jstr(it, "title"));
      c.cover = httpsUrl(jstr(it, "cover"));
      c.desc = stripHtml(jstr(it, "subTitle"));
      c.meta = seasonCardMeta(it, tab);
      c.dur = stripHtml(jstr(it, "index_show"));
      if (c.dur.empty()) c.dur = tab == 3 ? "番剧" : "影视";
      c.up = tab == 3 ? "番剧" : "影视";
      c.tab = tab;
      c.pgc = true;
      c.seasonId = jll(it, "season_id");
      unsigned h = 2166136261u;
      for (unsigned char ch : c.title) h = (h ^ ch) * 16777619u;
      c.seed = static_cast<int>(h % 360);
      if (!c.title.empty()) out.push_back(c);
    }
  } else if (tab == 5) {
    std::string url = std::string(kLive) + "/room/v1/room/get_user_recommend?page=" + std::to_string(page) + "&page_size=18";
    if (!httpJson(a, url, j, err)) return false;
    const Json* d = j.get("data");
    if (!d || !d->isArr()) {
      err = "直播接口没有返回内容";
      return false;
    }
    for (const Json& it : d->arr) {
      Card c;
      c.title = stripHtml(jstr(it, "title"));
      c.up = stripHtml(jstr(it, "uname"));
      c.cover = httpsUrl(jstr(it, "user_cover"));
      if (c.cover.empty()) c.cover = httpsUrl(jstr(it, "system_cover"));
      if (c.cover.empty()) c.cover = httpsUrl(jstr(it, "cover"));
      c.meta = fmtCount(jll(it, "online")) + "人气";
      c.face = httpsUrl(jstr(it, "face"));
      std::string area = stripHtml(jstr(it, "areaName"));
      if (!area.empty()) c.meta += " · " + area;
      c.desc = area.empty() ? ("直播中 · " + c.up) : area;
      c.dur = "LIVE";
      c.live = true;
      c.roomId = jll(it, "roomid");
      c.tab = 5;
      unsigned h = 2166136261u;
      for (unsigned char ch : c.title) h = (h ^ ch) * 16777619u;
      c.seed = static_cast<int>(h % 360);
      if (!c.title.empty()) out.push_back(c);
    }
  }
  return !out.empty();
}


static std::string urlEnc(const std::string& s) {
  static const char* hex = "0123456789ABCDEF";
  std::string o;
  for (unsigned char c : s) {
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o.push_back((char)c);
    else { o.push_back('%'); o.push_back(hex[c >> 4]); o.push_back(hex[c & 15]); }
  }
  return o;
}

// 通用搜索：返回原始 data.result 数组；失败时 err 带 code/msg。
static bool searchRaw(const Auth& a, const std::string& type, const std::string& query,
                      int page, Json& j, std::string& err) {
  std::string url = std::string("https://api.bilibili.com/x/web-interface/search/type?search_type=") +
                    type + "&keyword=" + urlEnc(query) + "&page=" + std::to_string(page < 1 ? 1 : page) +
                    "&pagesize=30";
  int code = 0; std::string msg;
  if (!httpJson(a, url, j, err, &code, &msg)) return false;
  if (code != 0) { err = msg.empty() ? ("搜索失败 " + std::to_string(code)) : msg; return false; }
  return true;
}

bool searchUsers(const Auth& a, const std::string& query, std::vector<Card>& out,
                 int& numResults, std::string& err, int page) {
  out.clear(); numResults = 0;
  Json j;
  if (!searchRaw(a, "bili_user", query, page, j, err)) return false;
  const Json* d = j.get("data");
  if (!d) return false;
  numResults = static_cast<int>(d->intOf("numResults"));
  const Json* arr = d->get("result");
  if (!arr || !arr->isArr()) return true;
  for (const Json& it : arr->arr) {
    Card c;
    c.mid = jll(it, "mid");
    c.title = stripHtml(jstr(it, "uname"));
    c.up = "UP主";
    c.face = httpsUrl(jstr(it, "upic"));
    c.cover = c.face;
    long long fans = jll(it, "fans");
    c.meta = fmtCount(fans) + "粉丝";
    const Json* ov = it.get("official_verify");
    if (ov) { std::string desc = jstr(*ov, "desc"); if (!desc.empty()) c.meta += " · " + desc; }
    c.desc = stripHtml(jstr(it, "usign"));
    c.tab = -1;
    if (!c.title.empty()) out.push_back(c);
  }
  return true;
}

bool searchPgc(const Auth& a, const std::string& query, std::vector<Card>& out,
               int& numResults, std::string& err, int page) {
  out.clear(); numResults = 0;
  for (const char* type : {"media_bangumi", "media_ft"}) {
    Json j;
    std::string e;
    if (!searchRaw(a, type, query, page, j, e)) { if (out.empty()) err = e; continue; }
    const Json* d = j.get("data");
    if (!d) continue;
    numResults += static_cast<int>(d->intOf("numResults"));
    const Json* arr = d->get("result");
    if (!arr || !arr->isArr()) continue;
    for (const Json& it : arr->arr) {
      Card c;
      c.pgc = true;
      c.seasonId = jll(it, "season_id");
      c.title = stripHtml(jstr(it, "title"));
      c.cover = httpsUrl(jstr(it, "cover"));
      c.meta = jstr(it, "index_show");
      if (c.meta.empty()) c.meta = std::string(type == std::string("media_ft") ? "影视" : "番剧");
      double score = jnum(it, "score");
      if (score > 0) c.meta += " · " + std::to_string(score).substr(0, 3) + "分";
      c.tname = type == std::string("media_ft") ? "影视" : "番剧";
      c.tab = -1;
      if (c.seasonId && !c.title.empty()) out.push_back(c);
    }
  }
  return !out.empty();
}

bool searchLives(const Auth& a, const std::string& query, std::vector<Card>& out,
                 int& numResults, std::string& err, int page) {
  out.clear(); numResults = 0;
  Json j;
  if (!searchRaw(a, "live_room", query, page, j, err)) return false;
  const Json* d = j.get("data");
  if (!d) return false;
  numResults = static_cast<int>(d->intOf("numResults"));
  const Json* arr = d->get("result");
  if (!arr || !arr->isArr()) return true;
  for (const Json& it : arr->arr) {
    Card c;
    c.live = true;
    c.roomId = jll(it, "roomid");
    c.title = stripHtml(jstr(it, "title"));
    c.up = jstr(it, "uname");
    c.cover = httpsUrl(jstr(it, "user_cover"));
    if (c.cover.empty()) c.cover = httpsUrl(jstr(it, "cover"));
    c.meta = fmtCount(jll(it, "online")) + "人气";
    std::string area = jstr(it, "areaName");
    if (!area.empty()) c.meta += " · " + area;
    c.dur = "LIVE"; c.tab = -1;
    if (c.roomId && !c.title.empty()) out.push_back(c);
  }
  return true;
}

bool searchVideos(const Auth& a, const std::string& query, std::vector<Card>& out,
                  int& numResults, std::string& err, int page) {
  out.clear();
  numResults = 0;
  std::vector<bili::Track> tracks;
  if (!bili::search(a, query, page < 1 ? 1 : page, tracks, numResults, &err)) return false;
  for (const auto& t : tracks) {
    Card c;
    c.bvid = t.bvid;
    c.aid = t.aid;
    c.cid = t.cid;
    c.title = t.title;
    c.up = t.author;
    c.cover = httpsUrl(t.cover);
    c.desc = t.desc;
    c.play = t.play;
    c.durationSec = t.duration;
    c.pubdate = t.pubdate;
    c.dur = fmtDuration(c.durationSec);
    c.meta = fmtCount(c.play) + "播放";
    c.tab = -1;
    unsigned h = 2166136261u;
    for (unsigned char ch : c.bvid) h = (h ^ ch) * 16777619u;
    c.seed = static_cast<int>(h % 360);
    out.push_back(c);
  }
  return true;
}

static void parseComment(const Json& it, Comment& c, bool children) {
  const Json* member = it.get("member");
  if (member) {
    c.user = stripHtml(jstr(*member, "uname"));
    c.avatar = httpsUrl(jstr(*member, "face"));
    if (c.avatar.empty()) c.avatar = httpsUrl(jstr(*member, "avatar"));
    const Json* lv = member->get("level_info");
    if (lv) c.level = static_cast<int>(lv->intOf("current_level"));
  }
  const Json* content = it.get("content");
  if (content) {
    c.text = stripHtml(jstr(*content, "message"));
    const Json* em = content->get("emote");
    if (em && em->isObj()) {
      for (const auto& kv : em->obj) {
        std::string url = httpsUrl(jstr(kv.second, "url"));
        if (!url.empty()) c.emotes[kv.first] = url;
      }
    }
  }
  c.rpid = jll(it, "rpid");
  c.like = jll(it, "like");
  c.replies = static_cast<int>(jll(it, "rcount"));
  c.time = fmtDate(jll(it, "ctime"));
  if (c.user.empty()) c.user = "匿名用户";
  if (children) {
    const Json* arr = it.get("replies");
    if (arr && arr->isArr()) {
      for (const Json& sub : arr->arr) {
        Comment sc;
        parseComment(sub, sc, false);
        if (!sc.text.empty()) c.children.push_back(std::move(sc));
        if (c.children.size() >= 3) break;
      }
      c.subLoaded = !c.children.empty() && static_cast<int>(c.children.size()) >= c.replies;
    }
  }
}

bool fetchCommentsFor(const Auth& a, int type, long long oid, std::vector<Comment>& out,
                      int& total, std::string& err) {
  out.clear();
  total = 0;
  if (oid <= 0 || type <= 0) {
    err = "没有评论 id";
    return false;
  }
  Json j;
  std::string url = std::string(kApi) + "/x/v2/reply/main?type=" + std::to_string(type) +
                    "&oid=" + std::to_string(oid) + "&mode=3&next=0&ps=20";
  int code = 0;
  bool ok = httpJson(a, url, j, err, &code);
  // reply/main 对动态/风控场景可能直接 -412；任何失败都退回旧版评论接口再试一次。
  if (!ok) {
    std::string url2 = std::string(kApi) + "/x/v2/reply?type=" + std::to_string(type) +
                       "&oid=" + std::to_string(oid) + "&sort=2&ps=20&pn=1";
    std::string e2;
    Json j2;
    if (httpJson(a, url2, j2, e2)) {
      j = std::move(j2);
      ok = true;
      err.clear();
    } else if (!e2.empty()) {
      err = e2;
    }
  }
  if (!ok) return false;
  const Json* d = j.get("data");
  if (!d) {
    err = "评论接口没有数据";
    return false;
  }
  const Json* cur = d->get("cursor");
  if (cur) total = static_cast<int>(cur->intOf("all_count"));
  if (total <= 0) {
    const Json* page = d->get("page");
    if (page) total = static_cast<int>(page->intOf("acount"));
  }
  const Json* arr = d->get("replies");
  if ((!arr || !arr->isArr()) && d->get("top_replies")) arr = d->get("top_replies");
  if (!arr || !arr->isArr()) return true;
  for (const Json& it : arr->arr) {
    Comment c;
    parseComment(it, c, true);
    if (!c.text.empty()) out.push_back(std::move(c));
  }
  if (out.empty()) {
    // reply/main 对部分动态/视频会返回空数组，退回普通评论列表
    Json j2;
    std::string url2 = std::string(kApi) + "/x/v2/reply?type=" + std::to_string(type) +
                       "&oid=" + std::to_string(oid) + "&sort=2&ps=20&pn=1";
    if (httpJson(a, url2, j2, err)) {
      const Json* d2 = j2.get("data");
      const Json* a2 = d2 ? d2->get("replies") : nullptr;
      if (d2 && total <= 0) {
        const Json* pg = d2->get("page");
        if (pg) total = static_cast<int>(pg->intOf("acount"));
      }
      if (a2 && a2->isArr()) {
        for (const Json& it : a2->arr) {
          Comment c;
          parseComment(it, c, true);
          if (!c.text.empty()) out.push_back(std::move(c));
        }
      }
    }
  }
  return true;
}

bool fetchCommentsPage(const Auth& a, int type, long long oid, int pn, int ps,
                       std::vector<Comment>& out, int& total, std::string& err) {
  out.clear();
  total = 0;
  if (oid <= 0 || type <= 0 || pn <= 0) {
    err = "没有评论 id";
    return false;
  }
  Json j;
  std::string url = std::string(kApi) + "/x/v2/reply?type=" + std::to_string(type) +
                    "&oid=" + std::to_string(oid) + "&sort=2&ps=" + std::to_string(ps) +
                    "&pn=" + std::to_string(pn);
  if (!httpJson(a, url, j, err)) return false;
  const Json* d = j.get("data");
  if (!d) {
    err = "评论接口没有数据";
    return false;
  }
  const Json* pg = d->get("page");
  if (pg) total = static_cast<int>(pg->intOf("acount"));
  if (total <= 0) {
    const Json* cur = d->get("cursor");
    if (cur) total = static_cast<int>(cur->intOf("all_count"));
  }
  const Json* arr = d->get("replies");
  if (!arr || !arr->isArr()) return true;
  for (const Json& it : arr->arr) {
    Comment c;
    parseComment(it, c, true);
    if (!c.text.empty()) out.push_back(std::move(c));
  }
  return true;
}

bool fetchComments(const Auth& a, long long aid, std::vector<Comment>& out, int& total,
                   std::string& err) {
  return fetchCommentsFor(a, 1, aid, out, total, err);
}

bool fetchSubRepliesFor(const Auth& a, int type, long long oid, long long root,
                        std::vector<Comment>& out, std::string& err, int pn, int ps) {
  out.clear();
  if (oid <= 0 || root <= 0) {
    err = "缺少评论 id";
    return false;
  }
  Json j;
  std::string url = std::string(kApi) + "/x/v2/reply/reply?type=" + std::to_string(type) +
                    "&oid=" + std::to_string(oid) + "&root=" + std::to_string(root) +
                    "&ps=" + std::to_string(ps) + "&pn=" + std::to_string(pn);
  if (!httpJson(a, url, j, err)) return false;
  const Json* d = j.get("data");
  if (!d) return false;
  const Json* arr = d->get("replies");
  if (!arr || !arr->isArr()) return true;
  for (const Json& it : arr->arr) {
    Comment c;
    parseComment(it, c, false);
    if (!c.text.empty()) out.push_back(std::move(c));
  }
  return true;
}

bool fetchSubReplies(const Auth& a, long long aid, long long root, std::vector<Comment>& out,
                     std::string& err, int pn, int ps) {
  return fetchSubRepliesFor(a, 1, aid, root, out, err, pn, ps);
}

static int jsonInt(const Json& j, const char* k) {
  const Json* p = j.get(k);
  if (!p) return 0;
  return static_cast<int>(std::atoll(p->strRaw().c_str()));
}

static void addDynImage(Dynamic& dy, const std::string& url, int w, int h) {
  if (url.empty()) return;
  for (const auto& im : dy.images)
    if (im.url == url) return;
  DynImage im;
  im.url = url;
  im.w = w;
  im.h = h;
  dy.images.push_back(std::move(im));
}

static void parseDynamicItem(const Json& it, Dynamic& dy, int depth) {
  dy.id = jstr(it, "id_str");
  const std::string ty = jstr(it, "type");
  if (ty == "DYNAMIC_TYPE_AV") dy.kind = "视频";
  else if (ty == "DYNAMIC_TYPE_DRAW") dy.kind = "图文";
  else if (ty == "DYNAMIC_TYPE_OPUS") dy.kind = "图文";
  else if (ty == "DYNAMIC_TYPE_FORWARD") dy.kind = "转发";
  else if (ty == "DYNAMIC_TYPE_ARTICLE") dy.kind = "专栏";
  else if (ty == "DYNAMIC_TYPE_LIVE_RCMD") dy.kind = "直播";
  else dy.kind = "动态";

  const Json* mods = it.get("modules");
  const Json* au = mods ? mods->get("module_author") : nullptr;
  if (au) {
    dy.user = stripHtml(jstr(*au, "name"));
    dy.face = httpsUrl(jstr(*au, "face"));
    dy.time = jstr(*au, "pub_time");
  }
  const Json* basic = it.get("basic");
  if (basic) {
    dy.commentType = jsonInt(*basic, "comment_type");
    if (dy.commentType <= 0) dy.commentType = 17;
    dy.commentOid = std::atoll(jstr(*basic, "comment_id_str").c_str());
  }
  const Json* stat = mods ? mods->get("module_stat") : nullptr;
  if (stat) {
    const Json* cm = stat->get("comment");
    const Json* lk = stat->get("like");
    if (cm) dy.commentCount = static_cast<long long>(cm->intOf("count"));
    if (lk) dy.likeCount = static_cast<long long>(lk->intOf("count"));
  }
  const Json* dm = mods ? mods->get("module_dynamic") : nullptr;
  if (dm) {
    const Json* desc = dm->get("desc");
    if (desc) {
      dy.text = stripHtml(jstr(*desc, "text"));
      // 转发/动态文字里的“查看图片”：图片不在 major.draw/opus，而在 rich_text_nodes[].pics
      const Json* nodes = desc->get("rich_text_nodes");
      if (nodes && nodes->isArr()) {
        for (const Json& nd : nodes->arr) {
          if (jstr(nd, "type") != "RICH_TEXT_NODE_TYPE_VIEW_PICTURE") continue;
          const Json* pics = nd.get("pics");
          if (!pics || !pics->isArr()) continue;
          for (const Json& pic : pics->arr)
            addDynImage(dy, httpsUrl(jstr(pic, "src")), jsonInt(pic, "width"), jsonInt(pic, "height"));
        }
      }
    }
    const Json* major = dm->get("major");
    if (major) {
      const Json* opus = major->get("opus");
      if (opus) {
        if (dy.text.empty()) {
          const Json* sm = opus->get("summary");
          if (sm) dy.text = stripHtml(jstr(*sm, "text"));
        }
        const Json* pics = opus->get("pics");
        if (pics && pics->isArr()) {
          for (const Json& pic : pics->arr)
            addDynImage(dy, httpsUrl(jstr(pic, "url")), jsonInt(pic, "width"), jsonInt(pic, "height"));
        }
      }
      const Json* draw = major->get("draw");
      if (draw) {
        const Json* items = draw->get("items");
        if (items && items->isArr()) {
          for (const Json& pic : items->arr)
            addDynImage(dy, httpsUrl(jstr(pic, "src")), jsonInt(pic, "width"), jsonInt(pic, "height"));
        }
      }
      const Json* av = major->get("archive");
      if (av) {
        dy.bvid = jstr(*av, "bvid");
        dy.title = stripHtml(jstr(*av, "title"));
        dy.cover = httpsUrl(jstr(*av, "cover"));
        if (dy.text.empty()) dy.text = dy.title;
        if (dy.images.empty()) addDynImage(dy, dy.cover, 16, 9);
      }
    }
  }
  if (ty == "DYNAMIC_TYPE_FORWARD" && depth < 3) {
    const Json* orig = it.get("orig");
    if (orig && orig->isObj()) {
      auto o = std::make_shared<Dynamic>();
      parseDynamicItem(*orig, *o, depth + 1);
      if (!o->user.empty() || !o->text.empty() || !o->bvid.empty())
        dy.orig = std::move(o);
    }
  }
  if (dy.commentOid <= 0) dy.commentOid = std::atoll(dy.id.c_str());
}

bool fetchDynamics(const Auth& a, std::vector<Dynamic>& out, std::string& err, int page,
                   long long offset, long long* nextOffset, bool* hasMore) {
  out.clear();
  Json j;
  std::string url = std::string(kApi) +
                    "/x/polymer/web-dynamic/v1/feed/all?features=itemOpusStyle";
  if (page > 1) url += "&page=" + std::to_string(page);
  if (offset > 0) url += "&offset=" + std::to_string(offset);
  int code = 0;
  std::string body;
  if (!httpJson(a, url, j, err, &code, &body)) return false;
  const Json* d = j.get("data");
  const Json* arr = d ? d->get("items") : nullptr;
  if (!arr || !arr->isArr()) {
    err = "动态为空或需要登录";
    return false;
  }
  if (nextOffset) {
    *nextOffset = 0;
    size_t pos = body.find("\"offset\":");
    if (pos != std::string::npos) {
      pos += 9;
      while (pos < body.size() && (body[pos] == ' ' || body[pos] == '\"')) ++pos;
      unsigned long long v = 0;
      while (pos < body.size() && body[pos] >= '0' && body[pos] <= '9') {
        v = v * 10 + (unsigned)(body[pos] - '0');
        ++pos;
      }
      *nextOffset = (long long)v;
    }
  }
  if (hasMore) *hasMore = d ? d->boolOf("has_more", true) : true;
  for (const Json& it : arr->arr) {
    Dynamic dy;
    parseDynamicItem(it, dy, 0);
    if (!dy.user.empty() || !dy.id.empty()) out.push_back(std::move(dy));
    if (out.size() >= 30) break;
  }
  return !out.empty();
}

bool fetchRelated(const Auth& a, const std::string& bvid, std::vector<Card>& out,
                  std::string& err) {
  out.clear();
  if (bvid.empty()) return false;
  Json j;
  std::string url = std::string(kApi) + "/x/web-interface/archive/related?bvid=" + bvid;
  if (!httpJson(a, url, j, err)) return false;
  const Json* d = j.get("data");
  if (!d || !d->isArr()) return false;
  for (const Json& it : d->arr) {
    if (!isVideoItem(it)) continue;
    out.push_back(videoCard(it, -1));
    if (out.size() >= 12) break;
  }
  return !out.empty();
}


bool fetchPgcDetail(const Auth& a, long long seasonId, Detail& out, std::string& err) {
  out = Detail{};
  out.pgc = true;
  out.seasonId = seasonId;
  if (seasonId <= 0) { err = "缺少 season_id"; return false; }
  const std::string url = std::string(kApi) + "/pgc/view/web/season?season_id=" +
                          std::to_string(seasonId);
  Json j;
  if (!httpJson(a, url, j, err)) return false;
  int code = j.intOf("code", 0);
  if (code != 0) { err = j.strOf("message", "番剧详情失败"); return false; }
  const Json* r = j.get("result");
  if (!r) { err = "番剧详情没有 result"; return false; }
  out.title = jstr(*r, "title");
  if (out.title.empty()) out.title = jstr(*r, "season_title");
  out.cover = httpsUrl(jstr(*r, "cover"));
  out.desc = jstr(*r, "evaluate");
  out.pgcType = static_cast<int>(jll(*r, "type"));
  out.author = out.pgcType == 2 ? "哔哩哔哩影视" : "哔哩哔哩番剧";
  out.tname = out.pgcType == 2 ? "影视" : "番剧";
  out.totalEp = static_cast<int>(jll(*r, "total"));
  if (const Json* ne = r->get("new_ep")) out.newEp = jstr(*ne, "desc");
  const Json* rating = r->get("rating");
  out.score = rating ? static_cast<double>(jll(*rating, "score")) : 0;
  const Json* stat = r->get("stat");
  out.play = stat ? jll(*stat, "views") : 0;
  out.danmaku = stat ? jll(*stat, "danmakus") : 0;
  out.likeCount = stat ? jll(*stat, "likes") : 0;
  out.favCount = stat ? jll(*stat, "favorites") : 0;
  out.meta = fmtCount(out.play) + "播放";
  if (out.score > 0) out.meta = std::to_string(out.score).substr(0, 3) + "分 · " + out.meta;
  const Json* us = r->get("user_status");
  out.following = us && jll(*us, "follow") != 0;
  long long lastEp = 0;
  if (us) { const Json* pg = us->get("progress"); if (pg) lastEp = jll(*pg, "last_ep_id"); }
  const Json* eps = r->get("episodes");
  int idx = 0;
  if (eps && eps->isArr()) {
    int i = 0;
    for (const Json& e : eps->arr) {
      PartInfo p;
      const std::string num = jstr(e, "title");
      const std::string longTitle = jstr(e, "long_title");
      p.title = num.empty() ? longTitle : ("第" + num + "话 " + longTitle);
      p.bvid = jstr(e, "bvid");
      p.cid = jll(e, "cid");
      p.epId = jll(e, "id");
      p.aid = jll(e, "aid");
      p.cover = httpsUrl(jstr(e, "cover"));
      p.badge = jstr(e, "badge");
      p.duration = static_cast<int>(jll(e, "duration") / 1000);
      if (p.duration <= 0) p.duration = static_cast<int>(jll(e, "duration") / 1000);
      out.parts.push_back(p);
      if (lastEp > 0 && p.epId == lastEp) idx = i;
      ++i;
    }
  }
  if (out.parts.empty()) { err = "番剧没有可播放的选集"; return false; }
  if (out.totalEp <= 0) out.totalEp = static_cast<int>(out.parts.size());
  if (out.totalEp > 0 && out.meta.find("全") == std::string::npos)
    out.meta += " · 全" + std::to_string(out.totalEp) + "话";
  out.pageIndex = idx;
  const PartInfo& cur = out.parts[static_cast<size_t>(idx)];
  out.epId = cur.epId; out.cid = cur.cid; out.aid = cur.aid;
  out.duration = cur.duration;
  out.loaded = true;
  return true;
}

bool fetchPgcDesc(const Auth& a, long long seasonId, std::string& desc, std::string& err) {
  desc.clear();
  if (seasonId <= 0) { err = "缺少 season_id"; return false; }
  Json j;
  const std::string url = std::string(kApi) + "/pgc/view/web/season?season_id=" +
                          std::to_string(seasonId);
  if (!httpJson(a, url, j, err)) return false;
  int code = j.intOf("code", 0);
  if (code != 0) { err = j.strOf("message", "番剧简介失败"); return false; }
  const Json* r = j.get("result");
  if (!r) { err = "番剧简介没有 result"; return false; }
  desc = jstr(*r, "evaluate");
  if (desc.empty()) desc = jstr(*r, "subtitle");
  return true;
}

bool fetchDetail(const Auth& a, const Card& card, Detail& out, std::string& err) {
  out = Detail{};
  if (card.pgc) {
    out.loaded = true;
    out.desc = card.desc.empty() ? (card.meta + (card.dur.empty() ? "" : " · " + card.dur))
                                 : card.desc;
    return true;
  }
  if (card.live) {
    out.loaded = true;
    out.desc = card.meta + " · 直播流播放待接入";
    return true;
  }
  if (card.bvid.empty()) {
    err = "这条内容没有 bvid";
    return false;
  }
  bili::Track t;
  t.bvid = card.bvid;
  t.cid = card.cid;
  if (!bili::videoDetail(a, card.bvid, t, &err)) return false;
  out.aid = t.aid;
  out.cid = t.cid;
  out.duration = t.duration;
  out.desc = t.desc;
  out.title = t.title;
  out.author = t.author;
  out.cover = t.cover;
  out.meta = fmtCount(t.play) + "播放";
  out.face = t.face;
  out.tname = t.tname;
  out.mid = t.mid;
  out.pubdate = t.pubdate;
  out.play = t.play;
  out.danmaku = t.danmaku;
  out.likeCount = t.likeCount;
  out.coinCount = t.coinCount;
  out.favCount = t.favCount;
  out.resumeSeconds = fetchResume(a, t.bvid, t.cid);
  for (const auto& ch : t.chapters) {
    PartInfo p;
    p.title = ch.title.empty() ? ch.part : ch.title;
    p.bvid = ch.bvid;
    p.cid = ch.cid;
    p.duration = ch.duration;
    if (p.title.empty()) p.title = "正片";
    if (p.cid > 0) out.parts.push_back(p);
  }
  if (out.parts.empty() && t.cid > 0) {
    PartInfo p;
    p.title = t.part.empty() ? "正片" : t.part;
    p.bvid = t.bvid;
    p.cid = t.cid;
    p.duration = t.duration;
    out.parts.push_back(p);
  }
  // 评论与相关推荐按“当前 tab”懒加载，避免每次打开视频都拉全量。
  out.loaded = true;
  return true;
}

bool fetchNav(const Auth& a, Profile& out, std::string& err) {
  Json j;
  if (!httpJson(a, std::string(kApi) + "/x/web-interface/nav", j, err)) return false;
  const Json* d = j.get("data");
  if (!d) return false;
  out.logged = d->boolOf("isLogin");
  out.name = stripHtml(jstr(*d, "uname"));
  out.face = httpsUrl(jstr(*d, "face"));
  out.mid = jll(*d, "mid");
  const Json* lv = d->get("level_info");
  if (lv) out.level = static_cast<int>(lv->intOf("current_level"));
  out.sign = stripHtml(jstr(*d, "sign"));
  // nav 本身不带关注/粉丝/获赞；单独取，失败不影响登录态。
  if (out.logged && out.mid > 0) {
    Json r;
    std::string e2;
    const std::string mid = std::to_string(out.mid);
    if (httpJson(a, std::string(kApi) + "/x/relation/stat?vmid=" + mid, r, e2)) {
      if (const Json* rd = r.get("data")) {
        out.following = static_cast<int>(rd->intOf("following"));
        out.follower = static_cast<int>(rd->intOf("follower"));
      }
    }
    if (httpJson(a, std::string(kApi) + "/x/space/upstat?mid=" + mid, r, e2)) {
      if (const Json* rd = r.get("data")) out.likes = rd->intOf("likes");
    }
  }
  return true;
}

bool fetchHistory(const Auth& a, std::vector<Card>& out, std::string& err,
                  long long maxCursor, long long viewAt, long long* nextMax,
                  long long* nextViewAt, bool* hasMore) {
  out.clear();
  Json j;
  std::string url = std::string(kApi) + "/x/web-interface/history/cursor?ps=18&max=" +
                    std::to_string(maxCursor) + "&view_at=" + std::to_string(viewAt);
  if (hasMore) *hasMore = false;
  if (!httpJson(a, url, j, err)) return false;
  const Json* d = j.get("data");
  const Json* arr = d ? d->get("list") : nullptr;
  if (!arr || !arr->isArr()) {
    err = "历史记录为空或需要登录";
    return false;
  }
  const Json* cur = d ? d->get("cursor") : nullptr;
  if (cur) {
    if (nextMax) *nextMax = jll(*cur, "max");
    if (nextViewAt) *nextViewAt = jll(*cur, "view_at");
  }
  if (hasMore) *hasMore = arr->arr.size() >= 18;
  if (nextMax && *nextMax == 0) *nextMax = maxCursor;
  for (const Json& it : arr->arr) {
    Card c;
    c.bvid = jstr(it, "bvid");
    c.aid = jll(it, "aid");
    c.cid = jll(it, "cid");
    const Json* hh = it.get("history");
    if (hh) {
      if (c.bvid.empty()) c.bvid = jstr(*hh, "bvid");
      if (c.aid == 0) c.aid = jll(*hh, "oid");
      if (c.cid == 0) c.cid = jll(*hh, "cid");
    }
    c.title = stripHtml(jstr(it, "title"));
    c.up = stripHtml(jstr(it, "author_name"));
    c.cover = httpsUrl(jstr(it, "cover"));
    c.durationSec = static_cast<int>(jnum(it, "duration"));
    c.dur = fmtDuration(c.durationSec);
    c.meta = fmtDate(jll(it, "view_at")) + " 观看";
    c.tab = -1;
    unsigned h = 2166136261u;
    for (unsigned char ch : c.bvid) h = (h ^ ch) * 16777619u;
    c.seed = static_cast<int>(h % 360);
    if (!c.bvid.empty()) out.push_back(c);
  }
  return !out.empty();
}

static std::string formEncode(const std::string& s) {
  static const char* hex = "0123456789ABCDEF";
  std::string o;
  for (unsigned char c : s) {
    if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      o += static_cast<char>(c);
    } else {
      o += '%';
      o += hex[c >> 4];
      o += hex[c & 15];
    }
  }
  return o;
}

static bool httpForm(const Auth& a, const std::string& url, const std::string& body,
                     Json& out, std::string& err) {
  std::string headers = "Referer: https://www.bilibili.com/\r\n";
  headers += "Origin: https://www.bilibili.com\r\n";
  headers += "Accept: application/json, text/plain, */*\r\n";
  std::string ck = a.cookieHeader();
  if (!ck.empty()) headers += "Cookie: " + ck + "\r\n";
  HttpResult r;
  std::string e;
  if (!builtinPostForm(url, body, headers, 20, r, &e)) {
    err = e.empty() ? "网络连接失败" : e;
    return false;
  }
  if (!jsonParse(r.body, out)) {
    err = "接口返回无法解析（HTTP " + std::to_string(r.status) + "）";
    return false;
  }
  int code = static_cast<int>(out.numOf("code", 0));
  if (code != 0) {
    std::string msg = out.strOf("message");
    err = msg.empty() ? ("接口错误 " + std::to_string(code)) : msg;
    return false;
  }
  return true;
}

int fetchResume(const Auth& a, const std::string& bvid, long long cid) {
  if (bvid.empty() || cid <= 0) return 0;
  Json j;
  std::string err;
  std::string url = std::string(kApi) + "/x/player/v2?bvid=" + bvid +
                    "&cid=" + std::to_string(cid);
  if (!httpJson(a, url, j, err)) return 0;
  const Json* d = j.get("data");
  if (!d) return 0;
  long long ms = jll(*d, "last_play_time");
  if (ms <= 0) return 0;
  int sec = static_cast<int>(ms / 1000);
  return sec < 3 ? 0 : sec;
}

bool reportProgress(const Auth& a, long long aid, long long cid, const std::string& bvid,
                    int playedSec, int durationSec, std::string& err) {
  if (!a.logged() || aid <= 0 || cid <= 0 || bvid.empty()) {
    err = "未登录或缺少 aid/cid";
    return false;
  }
  long long now = static_cast<long long>(time(nullptr));
  std::string body;
  auto add = [&](const char* k, const std::string& v) {
    if (!body.empty()) body += "&";
    body += k;
    body += "=";
    body += formEncode(v);
  };
  add("aid", std::to_string(aid));
  add("cid", std::to_string(cid));
  add("bvid", bvid);
  add("mid", a.mid);
  add("csrf", a.csrf);
  add("played_time", std::to_string(playedSec));
  add("real_played_time", std::to_string(playedSec));
  add("realtime", std::to_string(playedSec));
  add("start_ts", std::to_string(now));
  add("type", "3");
  add("sub_type", "0");
  add("play_type", "0");
  add("video_duration", std::to_string(durationSec));
  add("last_play_time", std::to_string(playedSec * 1000));
  Json j;
  std::string e;
  bool ok = httpForm(a, std::string(kApi) + "/x/click-interface/web/heartbeat", body, j, e);
  err = e;
  return ok;
}

bool fetchFavorites(const Auth& a, std::vector<Card>& out, std::string& err, int page) {
  out.clear();
  if (a.mid.empty()) {
    err = "登录信息不完整（缺少 UID），请重新扫码登录";
    return false;
  }
  Json j;
  std::string url = std::string(kApi) + "/x/v3/fav/folder/created/list-all?up_mid=" + a.mid;
  if (!httpJson(a, url, j, err)) return false;
  const Json* d = j.get("data");
  const Json* list = d ? d->get("list") : nullptr;
  long long mediaId = 0;
  std::string folderName;
  if (list && list->isArr()) {
    for (const Json& f : list->arr) {
      long long id = jll(f, "id");
      if (id == 0) id = jll(f, "fid");
      if (id > 0) { mediaId = id; folderName = jstr(f, "name"); break; }
    }
  }
  if (mediaId <= 0) {
    err = "没有可用的收藏夹";
    return false;
  }
  Json j2;
  std::string url2 = std::string(kApi) + "/x/v3/fav/resource/list?media_id=" +
                     std::to_string(mediaId) + "&pn=" + std::to_string(page < 1 ? 1 : page) +
                     "&ps=20&platform=web";
  if (!httpJson(a, url2, j2, err)) return false;
  const Json* d2 = j2.get("data");
  const Json* medias = d2 ? d2->get("medias") : nullptr;
  if (!medias || !medias->isArr() || medias->arr.empty()) {
    err = folderName.empty() ? "收藏夹为空" : ("收藏夹「" + folderName + "」为空");
    return false;
  }
  for (const Json& it : medias->arr) {
    if (jll(it, "attr") != 0) continue;  // 失效稿件
    Card c;
    c.bvid = jstr(it, "bvid");
    c.aid = jll(it, "id");
    c.title = stripHtml(jstr(it, "title"));
    c.cover = httpsUrl(jstr(it, "cover"));
    const Json* up = it.get("upper");
    if (up) c.up = stripHtml(jstr(*up, "name"));
    c.durationSec = static_cast<int>(jnum(it, "duration"));
    c.dur = fmtDuration(c.durationSec);
    c.desc = stripHtml(jstr(it, "intro"));
    c.meta = folderName.empty() ? "收藏" : (folderName + " 收藏");
    c.tab = -1;
    const Json* cnt = it.get("cnt_info");
    if (cnt) c.play = jll(*cnt, "play");
    unsigned h = 2166136261u;
    for (unsigned char ch : c.bvid) h = (h ^ ch) * 16777619u;
    c.seed = static_cast<int>(h % 360);
    if (!c.bvid.empty()) out.push_back(c);
  }
  if (out.empty()) {
    err = "收藏夹里没有可播放的视频";
    return false;
  }
  return true;
}

// ---------------------------------------------------------------- 播放页互动
bool fetchArchiveRelation(const bili::Auth& a, const std::string& bvid, bool& like, int& coin,
                          bool& favorite, std::string& err) {
  like = false; coin = 0; favorite = false;
  if (bvid.empty()) { err = "缺少 bvid"; return false; }
  Json j;
  std::string url = std::string(kApi) + "/x/web-interface/archive/relation?bvid=" + bvid;
  if (!httpJson(a, url, j, err)) return false;
  const Json* d = j.get("data");
  if (!d) { err = "互动状态为空"; return false; }
  like = d->boolOf("like", false);
  coin = static_cast<int>(d->intOf("coin", 0));
  favorite = d->boolOf("favorite", false);
  return true;
}

bool fetchUserRelation(const bili::Auth& a, long long mid, bool& following, std::string& err) {
  following = false;
  if (mid <= 0) { err = "缺少 UP 主 mid"; return false; }
  Json j;
  std::string url = std::string(kApi) + "/x/relation?fid=" + std::to_string(mid);
  if (!httpJson(a, url, j, err)) return false;
  const Json* d = j.get("data");
  if (!d) { err = "关注状态为空"; return false; }
  int attr = static_cast<int>(d->intOf("attribute", 0));
  following = (attr & 2) != 0;
  return true;
}

static bool postCsrfForm(const bili::Auth& a, const std::string& path, const std::string& body,
                         std::string& err) {
  Json j;
  std::string full = body;
  if (!a.csrf.empty()) full += "&csrf=" + formEncode(a.csrf);
  if (!httpForm(a, std::string(kApi) + path, full, j, err)) return false;
  return true;
}

bool modifyFollow(const bili::Auth& a, long long mid, bool follow, std::string& err) {
  if (!a.logged()) { err = "请先登录"; return false; }
  if (mid <= 0) { err = "缺少 UP 主 mid"; return false; }
  std::string body = "fid=" + std::to_string(mid) + "&act=" + (follow ? "1" : "2") +
                     "&re_src=11";
  return postCsrfForm(a, "/x/relation/modify", body, err);
}

bool modifyLike(const bili::Auth& a, const std::string& bvid, bool like, std::string& err) {
  if (!a.logged()) { err = "请先登录"; return false; }
  if (bvid.empty()) { err = "缺少 bvid"; return false; }
  std::string body = "bvid=" + formEncode(bvid) + "&like=" + (like ? "1" : "2");
  return postCsrfForm(a, "/x/web-interface/archive/like", body, err);
}

bool addCoin(const bili::Auth& a, const std::string& bvid, int multiply, std::string& err) {
  if (!a.logged()) { err = "请先登录"; return false; }
  if (bvid.empty()) { err = "缺少 bvid"; return false; }
  int n = multiply < 1 ? 1 : (multiply > 2 ? 2 : multiply);
  std::string body = "bvid=" + formEncode(bvid) + "&multiply=" + std::to_string(n) +
                     "&select_like=0";
  return postCsrfForm(a, "/x/web-interface/coin/add", body, err);
}

static bool firstFavFolder(const bili::Auth& a, long long& id, std::string& err) {
  id = 0;
  if (a.mid.empty()) { err = "请先登录"; return false; }
  Json j;
  std::string url = std::string(kApi) + "/x/v3/fav/folder/created/list-all?up_mid=" + a.mid;
  if (!httpJson(a, url, j, err)) return false;
  const Json* d = j.get("data");
  const Json* list = d ? d->get("list") : nullptr;
  if (!list || !list->isArr()) { err = "没有可用的收藏夹"; return false; }
  for (const Json& f : list->arr) {
    long long fid = jll(f, "id");
    if (fid == 0) fid = jll(f, "fid");
    if (fid > 0) { id = fid; return true; }
  }
  err = "没有可用的收藏夹";
  return false;
}

bool modifyFavorite(const bili::Auth& a, long long aid, bool add, std::string& err) {
  if (!a.logged()) { err = "请先登录"; return false; }
  if (aid <= 0) { err = "缺少稿件 aid"; return false; }
  long long folder = 0;
  if (!firstFavFolder(a, folder, err)) return false;
  std::string body = "rid=" + std::to_string(aid) + "&type=2&";
  body += add ? ("add_media_ids=" + std::to_string(folder))
              : ("del_media_ids=" + std::to_string(folder));
  return postCsrfForm(a, "/x/v3/fav/resource/deal", body, err);
}

}
  // namespace duo
