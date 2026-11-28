// bili_music —— B 站 Web 接口实现
#include "bili_api.h"

#include <sys/stat.h>

#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

#include "http.h"

namespace bili {

using namespace fq;

namespace {

const char* kApi = "https://api.bilibili.com";
const char* kWeb = "https://www.bilibili.com/";
const char* kPassport = "https://passport.bilibili.com";
const char* kLrcLib = "https://lrclib.net";
const char* kUa =
    "Mozilla/5.0 (X11; Linux aarch64) AppleWebKit/537.36 (KHTML, like Gecko) "
    "Chrome/131.0.0.0 Safari/537.36";

Paths g_paths;

std::string urlEncode(const std::string& s) {
  static const char* hex = "0123456789ABCDEF";
  std::string o;
  o.reserve(s.size() * 3);
  for (unsigned char c : s) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
        c == '_' || c == '.' || c == '~') {
      o.push_back(static_cast<char>(c));
    } else {
      o.push_back('%');
      o.push_back(hex[c >> 4]);
      o.push_back(hex[c & 0xF]);
    }
  }
  return o;
}

std::string stripHtml(const std::string& s) {
  std::string o;
  for (size_t i = 0; i < s.size();) {
    if (s[i] == '<') {
      size_t e = s.find('>', i);
      if (e == std::string::npos) break;
      i = e + 1;
    } else {
      o.push_back(s[i]);
      ++i;
    }
  }
  o = replaceAll(o, "&amp;", "&");
  o = replaceAll(o, "&quot;", "\"");
  o = replaceAll(o, "&#39;", "'");
  o = replaceAll(o, "&lt;", "<");
  o = replaceAll(o, "&gt;", ">");
  o = replaceAll(o, "&nbsp;", " ");
  o = toSimplified(normalizeSymbols(o));
  return trim(o);
}

std::string httpsUrl(std::string u) {
  if (u.rfind("//", 0) == 0) return "https:" + u;
  if (u.rfind("http://", 0) == 0) return "https://" + u.substr(7);
  return u;
}

std::string cookieValue(const HttpResult& r, const std::string& name) {
  for (const auto& c : r.cookies) {
    if (c.rfind(name + "=", 0) == 0) {
      std::string v = c.substr(name.size() + 1);
      size_t semi = v.find(';');
      if (semi != std::string::npos) v = v.substr(0, semi);
      return v;
    }
  }
  return "";
}

bool httpApi(const Auth& a, const std::string& url, const std::string& referer, int timeout,
             HttpResult& r, std::string* err) {
  std::string headers;
  if (!referer.empty()) headers += "Referer: " + referer + "\r\n";
  std::string ck = a.cookieHeader();
  if (!ck.empty()) headers += "Cookie: " + ck + "\r\n";
  headers += "Accept: application/json, text/plain, */*\r\n";
  return builtinFetch(url, headers, timeout, r, err);
}

// 首页拉一次完整 cookie（buvid3 / b_nut），写回 a
bool refreshBuvid(Auth& a) {
  HttpResult r;
  if (!httpApi(Auth{}, std::string(kWeb), "", 20, r, nullptr)) return false;
  std::string b3 = cookieValue(r, "buvid3");
  std::string b4 = cookieValue(r, "buvid4");
  if (!b3.empty()) a.buvid3 = b3;
  if (!b4.empty()) a.buvid4 = b4;
  return !a.buvid3.empty();
}

std::string jstr(const Json& j, const char* k) {
  const Json* p = j.get(k);
  return p ? p->strRaw() : "";
}
double jnum(const Json& j, const char* k) {
  const Json* p = j.get(k);
  return p ? p->num : 0;
}
long long jll(const Json& j, const char* k) {
  const Json* p = j.get(k);
  return p ? static_cast<long long>(p->num) : 0;
}

int parseDurationValue(const Json* v) {
  if (!v) return 0;
  if (v->type == Json::NUM) return static_cast<int>(v->num);
  if (v->type != Json::STR) return 0;
  const std::string& s = v->str;
  // "mm:ss" / "hh:mm:ss"
  int a = 0, b = 0, c = -1;
  if (sscanf(s.c_str(), "%d:%d:%d", &a, &b, &c) == 3) return a * 3600 + b * 60 + c;
  if (sscanf(s.c_str(), "%d:%d", &a, &b) == 2) return a * 60 + b;
  return atoi(s.c_str());
}

// 统一的接口调用：返回 false 表示网络/解析失败；code 为业务码
bool callJson(const Auth& a, const std::string& url, const std::string& referer, int timeout,
              Json& out, int& code, std::string& msg, std::string* err) {
  HttpResult r;
  std::string e;
  Auth tmp = a;
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (!httpApi(tmp, url, referer, timeout, r, &e)) {
      if (err) *err = e;
      return false;
    }
    std::string body = trim(r.body);
    if (!body.empty() && body[0] != '{' && body[0] != '[') {
      // 被风控成网页了
      if (attempt == 0 && refreshBuvid(tmp)) continue;
      if (err) *err = "unexpected html response";
      return false;
    }
    if (!jsonParse(body, out)) {
      if (err) *err = "json parse failed";
      return false;
    }
    code = out.intOf("code", 0);
    msg = out.strOf("message");
    if ((code == -412 || code == -352) && attempt == 0 && refreshBuvid(tmp)) continue;
    return true;
  }
  return false;
}

}  // namespace

// ================================================================ Auth
std::string Auth::cookieHeader() const {
  std::string c;
  auto add = [&](const char* k, const std::string& v) {
    if (v.empty()) return;
    if (!c.empty()) c += "; ";
    c += k;
    c += "=";
    c += v;
  };
  add("buvid3", buvid3);
  add("buvid4", buvid4);
  add("SESSDATA", sessdata);
  add("bili_jct", csrf);
  add("DedeUserID", mid);
  return c;
}

void Auth::load(const Paths& p) {
  std::ifstream f(p.data + "/session.ini");
  if (!f) return;
  std::string line;
  while (std::getline(f, line)) {
    line = trim(line);
    if (line.empty() || line[0] == '#') continue;
    size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string k = trim(line.substr(0, eq)), v = trim(line.substr(eq + 1));
    if (k == "buvid3") buvid3 = v;
    else if (k == "buvid4") buvid4 = v;
    else if (k == "sessdata") sessdata = v;
    else if (k == "refresh") refresh = v;
    else if (k == "csrf") csrf = v;
    else if (k == "mid") mid = v;
    else if (k == "uname") uname = v;
    else if (k == "avatar") avatar = v;
  }
}

void Auth::save(const Paths& p) const {
  std::string path = p.data + "/session.ini";
  FILE* f = fopen((path + ".tmp").c_str(), "wb");
  if (!f) return;
  fprintf(f,
          "# bili_music session\nbuvid3=%s\nbuvid4=%s\nsessdata=%s\nrefresh=%s\ncsrf=%s\n"
          "mid=%s\nuname=%s\navatar=%s\n",
          buvid3.c_str(), buvid4.c_str(), sessdata.c_str(), refresh.c_str(), csrf.c_str(),
          mid.c_str(), uname.c_str(), avatar.c_str());
  fclose(f);
  rename((path + ".tmp").c_str(), path.c_str());
  chmod(path.c_str(), 0600);
}

// ================================================================ init
void init(const Paths& p) {
  g_paths = p;
  std::string ca = p.assets + "/ca.pem";
  if (access(ca.c_str(), R_OK) == 0) httpSetCaFile(ca);
  httpSetUserAgent(kUa);
}

// ================================================================ buvid
bool ensureBuvid(Auth& a, std::string* err) {
  if (a.hasBuvid()) return true;
  HttpResult r;
  std::string e;
  if (httpApi(Auth{}, std::string(kApi) + "/x/frontend/finger/spi", std::string(kWeb), 15, r, &e)) {
    Json j;
    if (jsonParse(r.body, j)) {
      const Json* d = j.get("data");
      if (d) {
        std::string b3 = d->strOf("b_3"), b4 = d->strOf("b_4");
        if (!b3.empty()) a.buvid3 = b3;
        if (!b4.empty()) a.buvid4 = b4;
      }
    }
  }
  if (!a.hasBuvid()) refreshBuvid(a);
  if (!a.hasBuvid()) {
    if (err) *err = "无法获取 buvid（网络异常或被风控）";
    return false;
  }
  return true;
}

// ================================================================ 搜索
bool search(const Auth& a, const std::string& keyword, int page, std::vector<Track>& out,
            int& numResults, std::string* err) {
  out.clear();
  numResults = 0;
  if (keyword.empty()) return false;
  std::string url = std::string(kApi) + "/x/web-interface/search/type?search_type=video&keyword=" +
                    urlEncode(keyword) + "&page=" + std::to_string(page) + "&pagesize=30";
  Json j;
  int code = 0;
  std::string msg;
  if (!callJson(a, url, kWeb, 20, j, code, msg, err)) return false;
  if (code != 0) {
    if (err) *err = msg.empty() ? ("搜索失败 " + std::to_string(code)) : msg;
    return false;
  }
  const Json* d = j.get("data");
  if (!d) return false;
  numResults = static_cast<int>(jnum(*d, "numResults"));
  const Json* arr = d->get("result");
  if (!arr || !arr->isArr()) return true;
  for (const Json& it : arr->arr) {
    if (jstr(it, "type") != "video") continue;
    Track t;
    t.bvid = jstr(it, "bvid");
    t.aid = jll(it, "aid");
    t.title = stripHtml(jstr(it, "title"));
    t.author = jstr(it, "author");
    t.cover = httpsUrl(jstr(it, "pic"));
    t.mid = jll(it, "mid");
    t.duration = parseDurationValue(it.get("duration"));
    t.play = jll(it, "play");
    t.pubdate = jll(it, "pubdate");
    t.desc = jstr(it, "description");
    t.audio = cleanTitle(t.title, nullptr);
    if (t.valid()) out.push_back(t);
  }
  return true;
}

// ================================================================ 排行
bool ranking(const Auth& a, int rid, std::vector<Track>& out, std::string* err) {
  out.clear();
  std::string url = std::string(kApi) + "/x/web-interface/ranking/v2?rid=" + std::to_string(rid) +
                    "&type=all";
  Json j;
  int code = 0;
  std::string msg;
  if (!callJson(a, url, kWeb, 20, j, code, msg, err)) return false;
  if (code != 0) {
    if (err) *err = msg.empty() ? ("排行失败 " + std::to_string(code)) : msg;
    return false;
  }
  const Json* d = j.get("data");
  const Json* arr = d ? d->get("list") : nullptr;
  if (!arr || !arr->isArr()) return false;
  for (const Json& it : arr->arr) {
    Track t;
    t.bvid = jstr(it, "bvid");
    t.aid = jll(it, "aid");
    t.cid = jll(it, "cid");
    t.title = stripHtml(jstr(it, "title"));
    t.cover = httpsUrl(jstr(it, "pic"));
    t.duration = parseDurationValue(it.get("duration"));
    t.pubdate = jll(it, "pubdate");
    t.audio = cleanTitle(t.title, nullptr);
    const Json* owner = it.get("owner");
    if (owner) {
      t.author = jstr(*owner, "name");
      t.mid = jll(*owner, "mid");
    }
    const Json* stat = it.get("stat");
    if (stat) t.play = jll(*stat, "view");
    if (t.valid()) out.push_back(t);
  }
  return !out.empty();
}

// ================================================================ 联想
bool suggest(const std::string& keyword, std::vector<std::string>& out, std::string* err) {
  out.clear();
  if (keyword.empty()) return false;
  std::string url = "https://s.search.bilibili.com/main/suggest?term=" + urlEncode(keyword) +
                    "&main_ver=v1&func=suggest&suggest_type=accurate&sub_type=tag&tag_num=8";
  HttpResult r;
  std::string e;
  if (!httpApi(Auth{}, url, kWeb, 10, r, &e)) {
    if (err) *err = e;
    return false;
  }
  Json j;
  if (!jsonParse(r.body, j)) return false;
  const Json* res = j.get("result");
  const Json* tag = res ? res->get("tag") : nullptr;
  if (!tag || !tag->isArr()) return false;
  for (const Json& it : tag->arr) {
    std::string v = it.strOf("value");
    if (!v.empty()) out.push_back(v);
    if (out.size() >= 8) break;
  }
  return !out.empty();
}

// ================================================================ 详情
bool fetchCardMeta(const Auth& a, const std::string& bvid, CardMeta& out, std::string* err) {
  out = CardMeta{};
  std::string url = std::string(kApi) + "/x/web-interface/archive/desc?bvid=" + urlEncode(bvid);
  Json j;
  int code = 0;
  std::string msg;
  std::string descErr;
  bool descOk = false;
  if (callJson(a, url, kWeb, 8, j, code, msg, &descErr) && code == 0) {
    const Json* d = j.get("data");
    if (d && d->type == Json::STR) out.desc = stripHtml(d->str);
    descOk = true;
  }
  // 旧接口兜底：desc 接口异常时再拉一次详情（慢，但只在异常时发生）
  if (!descOk) {
    Track t;
    std::string detailErr;
    if (videoDetail(a, bvid, t, &detailErr, 8)) {
      out.desc = t.desc;
      descOk = true;
    } else if (err) {
      *err = detailErr.empty() ? descErr : detailErr;
    }
  }
  std::vector<std::string> tags;
  std::string tagErr;
  if (videoTags(a, bvid, tags, &tagErr)) out.tags = tags;
  if (!descOk && out.tags.empty()) {
    if (err && err->empty()) *err = tagErr.empty() ? "简介与标签都为空" : tagErr;
    return false;
  }
  return true;
}

bool videoTags(const Auth& a, const std::string& bvid, std::vector<std::string>& out,
               std::string* err) {
  out.clear();
  std::string url = std::string(kApi) + "/x/tag/archive/tags?bvid=" + urlEncode(bvid);
  Json j;
  int code = 0;
  std::string msg;
  if (!callJson(a, url, kWeb, 15, j, code, msg, err)) return false;
  if (code != 0) {
    if (err) *err = msg.empty() ? ("标签失败 " + std::to_string(code)) : msg;
    return false;
  }
  const Json* d = j.get("data");
  if (!d || !d->isArr()) return false;
  for (const Json& it : d->arr) {
    std::string name = stripHtml(jstr(it, "tag_name"));
    if (name.empty()) continue;
    out.push_back(name);
    if (out.size() >= 5) break;
  }
  return !out.empty();
}

bool videoDetail(const Auth& a, const std::string& bvid, Track& out, std::string* err, int timeoutSec) {
  std::string url = std::string(kApi) + "/x/web-interface/view?bvid=" + urlEncode(bvid);
  Json j;
  int code = 0;
  std::string msg;
  if (!callJson(a, url, kWeb, timeoutSec, j, code, msg, err)) return false;
  if (code != 0) {
    if (err) *err = msg.empty() ? ("详情失败 " + std::to_string(code)) : msg;
    return false;
  }
  const Json* d = j.get("data");
  if (!d) return false;
  out.bvid = jstr(*d, "bvid");
  out.aid = jll(*d, "aid");
  out.title = stripHtml(jstr(*d, "title"));
  out.cover = httpsUrl(jstr(*d, "pic"));
  out.desc = stripHtml(jstr(*d, "desc"));
  if (out.desc.empty()) {
    const Json* dv2 = d->get("desc_v2");
    if (dv2 && dv2->isArr()) {
      for (const Json& part : dv2->arr) {
        std::string raw = stripHtml(jstr(part, "raw_text"));
        if (raw.empty()) continue;
        if (!out.desc.empty()) out.desc += "\n";
        out.desc += raw;
      }
    }
  }
  out.duration = parseDurationValue(d->get("duration"));
  out.pubdate = jll(*d, "pubdate");
  const Json* owner = d->get("owner");
  if (owner) {
    out.author = jstr(*owner, "name");
    out.mid = jll(*owner, "mid");
    out.face = httpsUrl(jstr(*owner, "face"));
  }
  out.tname = stripHtml(jstr(*d, "tname"));
  if (const Json* st = d->get("stat")) {
    out.play = jll(*st, "view");
    out.danmaku = jll(*st, "danmaku");
    out.likeCount = jll(*st, "like");
    out.coinCount = jll(*st, "coin");
    out.favCount = jll(*st, "favorite");
  }
  out.chapters.clear();
  out.chapterIndex = -1;
  // 分 P 多于一个时以分 P 表为准（用户说的“合集里的视频选集”就是分 P）；
  // 单 P 但属于某个合集时，才把整个合集当成播放列表。
  const Json* pages = d->get("pages");
  bool multiPage = pages && pages->isArr() && pages->arr.size() > 1;
  // 1) 合集（ugc_season）：每个条目是独立稿件，播放队列应该是整张选集表
  if (const Json* season = multiPage ? nullptr : d->get("ugc_season")) {
    const Json* sections = season->get("sections");
    if (sections && sections->isArr()) {
      for (const Json& sec : sections->arr) {
        const Json* eps = sec.get("episodes");
        if (!eps || !eps->isArr()) continue;
        for (const Json& ep : eps->arr) {
          Chapter ch;
          ch.bvid = jstr(ep, "bvid");
          ch.cid = jll(ep, "cid");
          ch.part = stripHtml(jstr(ep, "title"));
          const Json* arc = ep.get("arc");
          if (arc) {
            ch.title = stripHtml(jstr(*arc, "title"));
            ch.duration = parseDurationValue(arc->get("duration"));
          }
          if (ch.title.empty()) ch.title = ch.part;
          if (ch.part.empty()) ch.part = ch.title;
          if (ch.cid > 0 || !ch.bvid.empty()) out.chapters.push_back(ch);
        }
      }
    }
    if (!out.chapters.empty())
      logInfo("合集：%s「%s」共 %zu 集，首集 bvid=%s title=\"%s\"", bvid.c_str(),
              jstr(*season, "title").c_str(), out.chapters.size(), out.chapters[0].bvid.c_str(),
              out.chapters[0].title.c_str());
  }
  // 2) 多 P 稿件：pages[] 是分 P 表（优先于合集）
  if (pages && pages->isArr() && !pages->arr.empty() && out.chapters.empty()) {
    for (const Json& pg : pages->arr) {
      Chapter ch;
      ch.bvid = bvid;
      ch.cid = jll(pg, "cid");
      ch.page = static_cast<int>(jll(pg, "page"));
      ch.part = stripHtml(jstr(pg, "part"));
      ch.title = ch.part;
      ch.duration = parseDurationValue(pg.get("duration"));
      if (ch.cid > 0) out.chapters.push_back(ch);
    }
    if (out.chapters.size() > 1)
      logInfo("多 P 稿件：%s 共 %zu 个分 P，首个 part=\"%s\"", bvid.c_str(), out.chapters.size(),
              out.chapters[0].part.c_str());
  }
  // 3) 当前条目：按 cid 定位（cid 全局唯一），找不到就取第一条
  if (!out.chapters.empty()) {
    // 入参 cid 可能还是 0（搜索结果），先取接口返回的当前稿件 cid，否则永远定位到第 1 集
    long long wantCid = out.cid > 0 ? out.cid : jll(*d, "cid");
    std::string wantBvid = out.bvid;
    int at = 0;
    for (size_t i = 0; i < out.chapters.size(); ++i) {
      if (wantCid > 0 && out.chapters[i].cid == wantCid) {
        at = static_cast<int>(i);
        break;
      }
      if (!out.chapters[i].bvid.empty() && out.chapters[i].bvid == wantBvid) {
        at = static_cast<int>(i);
        break;
      }
    }
    out.chapterIndex = out.chapters.size() > 1 ? at : -1;
    const Chapter& cur = out.chapters[static_cast<size_t>(at)];
    if (!cur.bvid.empty()) out.bvid = cur.bvid;
    if (cur.cid > 0) out.cid = cur.cid;
    if (!cur.part.empty()) out.part = cur.part;
    if (out.duration <= 0) out.duration = cur.duration;
  }
  if (out.cid <= 0) out.cid = jll(*d, "cid");
  // 下屏显示音频名：合集 / 多 P 用条目名原样（"01_方大同 - 特别的人"），单 P 从标题里提取
  {
    std::string cand = out.part.empty() ? out.title : out.part;
    if (out.chapters.size() > 1) {
      out.audio = out.part;
    } else {
      out.audio = cleanTitle(cand, nullptr);
      if (out.audio.empty()) out.audio = cand;
    }
  }
  return out.valid() && out.cid > 0;
}

// ================================================================ 音源
bool playUrl(const Auth& a, const std::string& bvid, long long cid, int qualityPref,
             AudioStream& out, std::string* err) {
  std::string url = std::string(kApi) + "/x/player/playurl?bvid=" + urlEncode(bvid) +
                    "&cid=" + std::to_string(cid) + "&qn=80&fnver=0&fnval=1040&fourk=0";
  Json j;
  int code = 0;
  std::string msg;
  if (!callJson(a, url, kWeb, 25, j, code, msg, err)) return false;
  if (code != 0) {
    if (err) *err = msg.empty() ? ("取音源失败 " + std::to_string(code)) : msg;
    return false;
  }
  const Json* d = j.get("data");
  if (!d) return false;

  auto fill = [&](const Json* it) {
    if (!it) return false;
    out.url = it->strOf("base_url");
    if (out.url.empty()) out.url = it->strOf("baseUrl");
    out.backup = it->strOf("backup_url");
    if (out.backup.empty()) out.backup = it->strOf("backupUrl");
    out.mime = it->strOf("mime_type");
    if (out.mime.empty()) out.mime = it->strOf("mimeType");
    out.id = static_cast<int>(jnum(*it, "id"));
    out.bandwidth = jll(*it, "bandwidth");
    return !out.url.empty();
  };

  const Json* dash = d->get("dash");
  if (dash) {
    // flac（无损）单独一组
    const Json* flac = dash->get("flac");
    const Json* flacAudio = flac ? flac->get("audio") : nullptr;
    if (flacAudio) {
      const Json* first = flacAudio->isArr() ? flacAudio->at(0) : flacAudio;
      if (qualityPref == 0 && fill(first) && out.mime.find("flac") != std::string::npos) return true;
    }
    const Json* audios = dash->get("audio");
    if (audios && audios->isArr()) {
      // 期望的清晰度顺序
      const int wantHigh = 30280, wantMid = 30232, wantLow = 30216;
      const Json* chosen = nullptr;
      for (const Json& it : audios->arr) {
        int id = static_cast<int>(jnum(it, "id"));
        if (qualityPref == 1 && id == wantHigh) chosen = &it;
        else if (qualityPref == 2 && id == wantMid) chosen = &it;
        else if (qualityPref == 3 && id == wantLow) chosen = &it;
        if (chosen) break;
      }
      if (!chosen && qualityPref == 0) {
        for (const Json& it : audios->arr) {
          int id = static_cast<int>(jnum(it, "id"));
          if (id == wantHigh) chosen = &it;
        }
        if (!chosen) {
          for (const Json& it : audios->arr) {
            int id = static_cast<int>(jnum(it, "id"));
            if (id == wantMid) chosen = &it;
          }
        }
        if (!chosen && !audios->arr.empty()) chosen = &audios->arr[0];
      }
      if (!chosen && !audios->arr.empty()) chosen = &audios->arr[0];
      if (chosen && fill(chosen)) return true;
    }
  }
  // 老接口：durl（音视频合一）
  const Json* durl = d->get("durl");
  if (durl && durl->isArr() && !durl->arr.empty()) {
    out.url = jstr(durl->arr[0], "url");
    out.mime = "video/mp4";
    out.id = 0;
    return !out.url.empty();
  }
  if (err) *err = "没有可用的音频流";
  return false;
}

// ================================================================ 字幕
bool subtitles(const Auth& a, const std::string& bvid, long long cid,
               std::vector<SubtitleChoice>& out, std::string* err) {
  out.clear();
  std::string url = std::string(kApi) + "/x/player/wbi/v2?bvid=" + urlEncode(bvid) +
                    "&cid=" + std::to_string(cid);
  Json j;
  int code = 0;
  std::string msg;
  if (!callJson(a, url, kWeb, 15, j, code, msg, err)) return false;
  if (code != 0) return false;
  const Json* d = j.get("data");
  const Json* sub = d ? d->get("subtitle") : nullptr;
  const Json* arr = sub ? sub->get("subtitles") : nullptr;
  if (!arr || !arr->isArr()) return false;
  for (const Json& it : arr->arr) {
    SubtitleChoice c;
    c.lan = it.strOf("lan");
    c.label = it.strOf("lan_doc");
    c.url = httpsUrl(it.strOf("subtitle_url"));
    if (!c.url.empty()) out.push_back(c);
  }
  return !out.empty();
}

// ================================================================ 文本下载
bool fetchText(const std::string& url, std::string& out, std::string* err) {
  HttpResult r;
  std::string e;
  if (!httpApi(Auth{}, url, kWeb, 20, r, &e)) {
    if (err) *err = e;
    return false;
  }
  if (!r.ok()) {
    if (err) *err = "HTTP " + std::to_string(r.status);
    return false;
  }
  out = r.body;
  return true;
}

// ================================================================ LRC
static bool parseTimeTag(const std::string& s, double& t) {
  // mm:ss.xx / mm:ss / hh:mm:ss.xx
  int a = 0, b = 0;
  double c = 0;
  if (sscanf(s.c_str(), "%d:%d:%lf", &a, &b, &c) == 3) {
    t = a * 3600 + b * 60 + c;
    return true;
  }
  if (sscanf(s.c_str(), "%d:%d", &a, &b) == 2) {
    double frac = 0;
    size_t dot = s.find('.');
    if (dot != std::string::npos) frac = atof(s.c_str() + dot);
    t = a * 60 + b + frac;
    return true;
  }
  return false;
}

std::vector<LyricLine> parseLrc(const std::string& text) {
  std::vector<LyricLine> raw;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t nl = text.find('\n', pos);
    std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
    pos = (nl == std::string::npos) ? text.size() : nl + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    std::vector<double> times;
    size_t i = 0;
    while (i < line.size() && line[i] == '[') {
      size_t close = line.find(']', i);
      if (close == std::string::npos) break;
      std::string tag = line.substr(i + 1, close - i - 1);
      double t = 0;
      if (parseTimeTag(tag, t)) times.push_back(t);
      i = close + 1;
    }
    std::string body = toSimplified(trim(line.substr(i)));
    if (times.empty() || body.empty()) continue;
    for (double t : times) raw.push_back(LyricLine{t, 0, body});
  }
  std::sort(raw.begin(), raw.end(), [](const LyricLine& a, const LyricLine& b) {
    return a.from < b.from;
  });
  // 去掉相邻重复
  std::vector<LyricLine> out;
  for (const auto& l : raw) {
    if (!out.empty() && std::fabs(out.back().from - l.from) < 0.01 && out.back().text == l.text)
      continue;
    out.push_back(l);
  }
  for (size_t i = 0; i < out.size(); ++i) {
    out[i].to = (i + 1 < out.size()) ? out[i + 1].from : out[i].from + 6.0;
  }
  return out;
}

std::vector<LyricLine> parseBiliSubtitle(const std::string& jsonText) {
  std::vector<LyricLine> out;
  Json j;
  if (!jsonParse(jsonText, j)) return out;
  const Json* body = j.get("body");
  if (!body || !body->isArr()) return out;
  for (const Json& it : body->arr) {
    LyricLine l;
    l.from = jnum(it, "from");
    l.to = jnum(it, "to");
    l.text = jstr(it, "content");
    if (!l.text.empty() && l.to > l.from) out.push_back(l);
  }
  std::sort(out.begin(), out.end(), [](const LyricLine& a, const LyricLine& b) {
    return a.from < b.from;
  });
  for (size_t i = 0; i < out.size(); ++i) {
    if (out[i].to <= out[i].from)
      out[i].to = (i + 1 < out.size()) ? out[i + 1].from : out[i].from + 5.0;
  }
  return out;
}

// ================================================================ 标题清洗
static bool isNoiseWord(const std::string& w) {
  static const char* kNoise[] = {"4k",      "8k",     "1080p",   "720p",  "2160p",  "60fps",
                                 "高音质",  "无损",   "hi-res",  "hires", "官方",   "mv",
                                 "m/v",     "纯享",   "完整版",  "现场版", "live",  "歌词版",
                                 "动态歌词", "字幕版", "中文字幕", "超清", "修复版", "重制版",
                                 "高清",    "mv版",   "官方mv",  "正版",  "合集",   "精选",
                                 "1080p60", "杜比",   "全景声",  "中英字幕", "字幕", "独家",
                                 nullptr};
  std::string lw = lowerAscii(w);
  for (int i = 0; kNoise[i]; ++i) {
    std::string n = kNoise[i];
    if (lw == n) return true;
    // 允许英文词带符号包裹，例如 "【4K】"
    if (lw.find(n) != std::string::npos && n.size() >= 3) return true;
  }
  return false;
}

// 纯编号段（"01"、"P1"、"3."、"#"）——合集分 P 名常见前缀，不能当作歌名
static bool looksLikeIndex(const std::string& s) {
  bool hasDigit = false;
  for (unsigned char ch : s) {
    if (ch >= 0x80) return false;
    if (ch >= '0' && ch <= '9') {
      hasDigit = true;
      continue;
    }
    if (ch == 'p' || ch == 'P') continue;
    if (ch == ' ' || ch == '_' || ch == '.' || ch == '-' || ch == '#' || ch == '、') continue;
    return false;
  }
  return hasDigit;
}

static std::string stripBrackets(const std::string& s) {
  std::string o;
  int depth = 0;
  for (size_t i = 0; i < s.size();) {
    unsigned char c = s[i];
    if (c == 0xE3 && i + 2 < s.size() && s[i + 1] == 0x80 &&
        (s[i + 2] == 0x90 || s[i + 2] == 0x91)) {  // 《 》 保留
      o.append(s, i, 3);
      i += 3;
      continue;
    }
    if (c == 0xE3 && i + 2 < s.size() && s[i + 1] == 0x80 &&
        (s[i + 2] == 0x8C || s[i + 2] == 0x8D)) {  // 【 】
      depth += (s[i + 2] == 0x8C) ? 1 : -1;
      if (depth < 0) depth = 0;
      i += 3;
      continue;
    }
    if (c == '[') { ++depth; ++i; continue; }
    if (c == ']') { if (depth > 0) --depth; ++i; continue; }
    if (c == '(') { ++depth; ++i; continue; }
    if (c == ')') { if (depth > 0) --depth; ++i; continue; }
    if (c == 0xEF && i + 2 < s.size() && s[i + 1] == 0xBC &&
        (s[i + 2] == 0x88 || s[i + 2] == 0x89)) {  // （ ）
      depth += (s[i + 2] == 0x88) ? 1 : -1;
      if (depth < 0) depth = 0;
      i += 3;
      continue;
    }
    if (depth == 0) o.push_back(static_cast<char>(c));
    ++i;
  }
  return o;
}

std::string cleanTitle(const std::string& title, std::string* artistOut) {
  std::string src = stripHtml(title);
  std::string song;
  // 《...》 里的通常是歌名
  size_t a = src.find("《");
  if (a != std::string::npos) {
    size_t b = src.find("》", a);
    if (b != std::string::npos && b > a + 3) {
      song = src.substr(a + 3, b - (a + 3));
    }
  }
  std::string s = stripBrackets(src);
  // 统一分隔符
  for (const char* sep : {" – ", " — ", " - ", " | ", "|", "｜", "／", "_", "/"}) {
    s = replaceAll(s, sep, " - ");
  }
  s = replaceAll(replaceAll(s, "  ", " "), " - - ", " - ");
  // 切段
  std::vector<std::string> parts;
  size_t pos = 0;
  while (true) {
    size_t d = s.find(" - ", pos);
    parts.push_back(trim(s.substr(pos, d == std::string::npos ? std::string::npos : d - pos)));
    if (d == std::string::npos) break;
    pos = d + 3;
  }
  // 过滤空段与噪声段
  std::vector<std::string> keep;
  for (auto& p : parts) {
    if (p.empty()) continue;
    if (isNoiseWord(p)) continue;
    if (looksLikeIndex(p)) continue;  // "01" / "P1" 之类编号不是歌名
    keep.push_back(p);
  }
  std::string track = song;
  std::string artist;
  if (track.empty()) {
    if (keep.size() >= 2) {
      // 短的、没有数字的段更像歌手
      const std::string& x = keep[0];
      const std::string& y = keep[1];
      bool xLooksArtist = utf8Length(x) <= 12 && x.find_first_of("0123456789") == std::string::npos;
      if (xLooksArtist) {
        artist = x;
        track = y;
      } else {
        track = x;
        artist = y;
      }
    } else if (keep.size() == 1) {
      track = keep[0];
    }
  } else {
    // song 来自《》，剩余段里挑一段最像歌手的（短、无数字、不是歌名本身）
    for (const auto& p : keep) {
      if (p == track || p.empty()) continue;
      if (utf8Length(p) > 14) continue;
      if (p.find_first_of("0123456789") != std::string::npos) continue;
      if (p.find("《") != std::string::npos || p.find("》") != std::string::npos) continue;
      artist = p;
      break;
    }
  }
  if (track.empty()) track = trim(src);
  // 去掉歌名里的噪声词（逐个词替换）
  static const char* kDrop[] = {"【", "】", "（", "）", "(", ")", "[", "]", "官方MV", "MV", "mv",
                                "4K", "4k", "1080P", "无损", "高音质", "歌词版", nullptr};
  for (int i = 0; kDrop[i]; ++i) track = replaceAll(track, kDrop[i], "");
  // 去掉首尾残留标点
  while (!track.empty() && (track.front() == '-' || track.front() == ' ' || track.front() == '.'))
    track.erase(track.begin());
  while (!track.empty() && (track.back() == '-' || track.back() == ' ' || track.back() == '.'))
    track.pop_back();
  track = trim(track);
  if (artistOut) *artistOut = trim(artist);
  if (track.empty()) track = trim(src);
  return track;
}

// ================================================================ lrclib
static bool lrclibGet(const std::string& artist, const std::string& track,
                      std::vector<LyricLine>& out) {
  if (track.empty()) return false;
  std::string url = std::string(kLrcLib) + "/api/get?artist_name=" + urlEncode(artist) +
                    "&track_name=" + urlEncode(track);
  HttpResult r;
  std::string e;
  if (!httpApi(Auth{}, url, "", 12, r, &e)) {
    logWarn("lrclib get 请求失败: %s", e.c_str());
    return false;
  }
  if (r.status != 200) {
    logWarn("lrclib get 状态 %d", r.status);
    return false;
  }
  Json j;
  if (!jsonParse(r.body, j)) {
    logWarn("lrclib get 解析失败");
    return false;
  }
  std::string synced = j.strOf("syncedLyrics");
  if (synced.empty()) return false;
  out = parseLrc(synced);
  return !out.empty();
}

struct LrcHit {
  std::string track;
  std::string artist;
  std::string synced;
  int dur = 0;
};

// 从 vpos（指向值的开引号）解析一个 JSON 字符串
static std::string jsonStrAt(const std::string& s, size_t vpos) {
  std::string o;
  if (vpos >= s.size() || s[vpos] != '"') return o;
  size_t i = vpos + 1;
  while (i < s.size()) {
    char ch = s[i];
    if (ch == '"') break;
    if (ch == '\\' && i + 1 < s.size()) {
      char nx = s[i + 1];
      i += 2;
      switch (nx) {
        case 'n': o.push_back('\n'); break;
        case 'r': o.push_back('\r'); break;
        case 't': o.push_back('\t'); break;
        case 'b': o.push_back('\b'); break;
        case 'f': o.push_back('\f'); break;
        case '"': o.push_back('"'); break;
        case '\\': o.push_back('\\'); break;
        case '/': o.push_back('/'); break;
        case 'u': {
          if (i + 4 <= s.size()) {
            unsigned cp = 0;
            bool hexOk = true;
            for (int k = 0; k < 4; ++k) {
              char h = s[i + k];
              cp <<= 4;
              if (h >= '0' && h <= '9') cp |= static_cast<unsigned>(h - '0');
              else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned>(h - 'a' + 10);
              else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned>(h - 'A' + 10);
              else { hexOk = false; break; }
            }
            if (hexOk) {
              i += 4;
              o += utf8Encode(cp);
            }
          }
          break;
        }
        default: o.push_back(nx); break;
      }
      continue;
    }
    o.push_back(ch);
    ++i;
  }
  return o;
}

// 把 lrclib /api/search 的数组响应切成逐条命中的精简结构
static void scanLrcHits(const std::string& body, std::vector<LrcHit>& hits) {
  static const std::string kTrack = "\"trackName\":\"";
  static const std::string kArtist = "\"artistName\":\"";
  static const std::string kSynced = "\"syncedLyrics\":\"";
  static const std::string kDur = "\"duration\":";
  size_t pos = 0;
  while (true) {
    size_t s = body.find(kTrack, pos);
    if (s == std::string::npos) break;
    size_t next = body.find(kTrack, s + kTrack.size());
    size_t end = next == std::string::npos ? body.size() : next;
    std::string seg = body.substr(s, end - s);
    LrcHit h;
    // key 的最后一个字符就是值的开引号，所以值起点要回退 1
    h.track = jsonStrAt(seg, seg.find(kTrack) + kTrack.size() - 1);
    size_t a = seg.find(kArtist);
    if (a != std::string::npos) h.artist = jsonStrAt(seg, a + kArtist.size() - 1);
    size_t y = seg.find(kSynced);
    if (y != std::string::npos) h.synced = jsonStrAt(seg, y + kSynced.size() - 1);
    size_t d = seg.find(kDur);
    if (d != std::string::npos) h.dur = atoi(seg.c_str() + d + kDur.size());
    hits.push_back(std::move(h));
    pos = end;
  }
}

// 只保留中日韩汉字 / 字母 / 数字，截断到 12 个字，用于标题被装饰词污染时的退化查询
static std::string shortenQuery(const std::string& s) {
  std::string o;
  int n = 0;
  for (uint32_t cp : utf8Decode(s)) {
    if (n >= 12) break;
    bool keep = (cp >= 0x4E00 && cp <= 0x9FFF) ||
                ((cp >= '0' && cp <= '9') || (cp >= 'a' && cp <= 'z') ||
                 (cp >= 'A' && cp <= 'Z') || cp == ' ');
    if (!keep) continue;
    o += utf8Encode(cp);
    ++n;
  }
  return trim(o);
}

static bool lrclibSearch(const std::string& q, int hintDuration, std::vector<LyricLine>& out) {
  if (q.empty()) return false;
  logInfo("lrclib 搜索：%s", q.c_str());
  std::string url = std::string(kLrcLib) + "/api/search?q=" + urlEncode(q);
  HttpResult r;
  std::string e;
  if (!httpApi(Auth{}, url, "", 12, r, &e)) {
    logWarn("lrclib 搜索请求失败: %s", e.c_str());
    return false;
  }
  if (!r.ok()) {
    logWarn("lrclib 搜索状态 %d", r.status);
    return false;
  }
  // 这个响应可能有 200KB+，完整 jsonParse 在掌机 CPU 上会卡住主线程几秒到几十秒，
  // 这里直接按字段扫描，只取需要的三段字符串。
  std::vector<LrcHit> hits;
  scanLrcHits(r.body, hits);
  const LrcHit* best = nullptr;
  int bestDiff = 1 << 30;
  for (const LrcHit& h : hits) {
    if (h.synced.empty()) continue;
    int diff = (hintDuration > 0 && h.dur > 0) ? std::abs(h.dur - hintDuration) : 0;
    if (diff < bestDiff) {
      bestDiff = diff;
      best = &h;
    }
  }
  if (!best) {
    logWarn("lrclib 搜索无同步歌词（%zu 条结果）", hits.size());
    return false;
  }
  if (hintDuration > 0 && bestDiff > std::max(30, hintDuration / 5)) {
    logWarn("lrclib 时长不匹配 best=%d hint=%d", best->dur, hintDuration);
    return false;  // 时长差太大，不匹配
  }
  logInfo("lrclib 命中：%s / %s (%ds)", best->track.c_str(), best->artist.c_str(), best->dur);
  out = parseLrc(best->synced);
  return !out.empty();
}

bool loadLyrics(const Auth& a, const Track& t, std::vector<LyricLine>& out, std::string* source,
                std::string* err) {
  out.clear();
  if (source) source->clear();
  if (t.bvid.empty()) return false;

  long long cid = t.cid;
  Track detail;
  if (cid <= 0) {
    if (videoDetail(a, t.bvid, detail, err)) cid = detail.cid;
  }
  if (cid > 0) {
    std::vector<SubtitleChoice> subs;
    if (subtitles(a, t.bvid, cid, subs, nullptr)) {
      // 中文优先
      std::sort(subs.begin(), subs.end(), [](const SubtitleChoice& x, const SubtitleChoice& y) {
        auto rank = [](const SubtitleChoice& c) {
          std::string l = lowerAscii(c.lan);
          if (l == "zh-cn" || l == "zh-hans" || l == "ai-zh") return 0;
          if (l.rfind("zh", 0) == 0) return 1;
          return 2;
        };
        return rank(x) < rank(y);
      });
      std::string text;
      if (fetchText(subs[0].url, text, nullptr)) {
        out = parseBiliSubtitle(text);
        if (!out.empty()) {
          if (source) *source = "B站字幕 · " + (subs[0].label.empty() ? subs[0].lan : subs[0].label);
          return true;
        }
      }
    }
  }

  std::string artist;
  std::string track;
  // 合集 / 多 P：真正的一首歌是条目名，别拿合集总标题去查歌词
  if (t.chapterIndex >= 0 && !t.part.empty()) {
    track = cleanTitle(t.part, &artist);
    if (track.empty()) track = t.part;
  } else {
    track = cleanTitle(t.title, &artist);
  }
  logInfo("歌词匹配：track=\"%s\" artist=\"%s\" cid=%lld", track.c_str(), artist.c_str(), t.cid);
  if (!artist.empty() && lrclibGet(artist, track, out)) {
    if (source) *source = "lrclib · " + (artist.empty() ? track : artist + " - " + track);
    return true;
  }
  std::string q = track;
  if (!artist.empty()) q += " " + artist;
  if (lrclibSearch(q, t.duration, out)) {
    if (source) *source = "lrclib 搜索 · " + q;
    return true;
  }
  // 退化：只用歌名主干、不限时长再试一次（标题里混了装饰词 / 时长对不上时救回来）
  std::string simple = shortenQuery(track);
  if (!simple.empty() && simple != q && lrclibSearch(simple, 0, out)) {
    if (source) *source = "lrclib 搜索(简化) · " + simple;
    return true;
  }
  if (err) *err = "未找到歌词（B 站无字幕，lrclib 无匹配）";
  return false;
}

// ================================================================ 扫码登录
bool qrStart(QrLogin& out, std::string* err) {
  HttpResult r;
  std::string e;
  if (!httpApi(Auth{}, std::string(kPassport) + "/x/passport-login/web/qrcode/generate", kWeb, 15, r,
               &e)) {
    if (err) *err = e;
    return false;
  }
  Json j;
  if (!jsonParse(r.body, j)) {
    if (err) *err = "解析二维码响应失败";
    return false;
  }
  const Json* d = j.get("data");
  if (!d) {
    if (err) *err = j.strOf("message", "取二维码失败");
    return false;
  }
  out.url = d->strOf("url");
  out.key = d->strOf("qrcode_key");
  return !out.url.empty() && !out.key.empty();
}

int qrPoll(const QrLogin& q, Auth& a, std::string* err) {
  std::string url = std::string(kPassport) +
                    "/x/passport-login/web/qrcode/poll?qrcode_key=" + urlEncode(q.key);
  HttpResult r;
  std::string e;
  if (!httpApi(Auth{}, url, kWeb, 15, r, &e)) {
    if (err) *err = e;
    return -1;
  }
  Json j;
  if (!jsonParse(r.body, j)) return -1;
  const Json* d = j.get("data");
  int st = d ? d->intOf("code", -1) : -1;
  if (st == 0) {
    a.sessdata = cookieValue(r, "SESSDATA");
    a.csrf = cookieValue(r, "bili_jct");
    a.mid = cookieValue(r, "DedeUserID");
    if (d) {
      a.refresh = d->strOf("refresh_token");
      std::string u = d->strOf("url");
      // URL 里也带 SESSDATA，cookie 没拿到时兜底
      auto param = [&](const char* k) {
        size_t p = u.find(std::string(k) + "=");
        if (p == std::string::npos) return std::string();
        p += strlen(k) + 1;
        size_t e2 = u.find('&', p);
        return u.substr(p, e2 == std::string::npos ? std::string::npos : e2 - p);
      };
      if (a.sessdata.empty()) a.sessdata = param("SESSDATA");
      if (a.csrf.empty()) a.csrf = param("bili_jct");
      if (a.mid.empty()) a.mid = param("DedeUserID");
    }
    // 取昵称
    if (!a.mid.empty()) {
      Json nav;
      int code = 0;
      std::string msg;
      if (callJson(a, std::string(kApi) + "/x/web-interface/nav", kWeb, 10, nav, code, msg, nullptr) &&
          code == 0) {
        const Json* data = nav.get("data");
        if (data) {
          a.uname = data->strOf("uname");
          a.avatar = httpsUrl(data->strOf("face"));
        }
      }
    }
    return 2;
  }
  if (st == 86101) return 0;
  if (st == 86090) return 1;
  return 3;
}

}  // namespace bili
