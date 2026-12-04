// playurl.cpp —— B 站 DASH 播放地址
//
// playurl 需要 wbi 签名：先用 nav 拿 img_key/sub_key，按固定表打乱后拼到
// 排序参数串尾部取 MD5。拿不到 nav 时退回不带签名的老接口。
#include "playurl.h"

#include <openssl/md5.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <map>
#include <mutex>

#include "core.h"
#include "http.h"

namespace duo {
using namespace fq;

namespace {

std::string urlEncode(const std::string& s);

const char* kApi = "https://api.bilibili.com";
const char* kReferer = "https://www.bilibili.com/";

std::string md5Hex(const std::string& in) {
  unsigned char digest[16];
  MD5(reinterpret_cast<const unsigned char*>(in.data()), in.size(), digest);
  char buf[33];
  for (int i = 0; i < 16; ++i) snprintf(buf + i * 2, 3, "%02x", digest[i]);
  buf[32] = 0;
  return std::string(buf);
}

const int kMixinKeyEncTab[] = {
    46, 47, 18, 2,  53, 8,  23, 32, 15, 50, 10, 31, 58, 3,  45, 35, 27, 43, 5,
    49, 33, 9,  42, 19, 29, 28, 14, 39, 12, 38, 41, 13, 37, 48, 7,  16, 24,
    55, 40, 61, 26, 17, 0,  1,  60, 51, 30, 4,  22, 25, 54, 21, 56, 59, 6,
    63, 57, 62, 11, 36, 20, 34, 44, 52};

std::string mixinKey(const std::string& raw) {
  std::string out;
  out.reserve(32);
  for (int i = 0; i < 32; ++i) {
    int idx = kMixinKeyEncTab[i];
    if (idx < static_cast<int>(raw.size())) out.push_back(raw[static_cast<size_t>(idx)]);
  }
  return out;
}

struct WbiKeys {
  std::string img;
  std::string sub;
  double fetchedAt = 0;
};

WbiKeys g_keys;
std::mutex g_keysMutex;

void parseJsonHeaders(const bili::Auth& a, std::string& headers) {
  headers = "Referer: ";
  headers += kReferer;
  headers += "\r\nOrigin: https://www.bilibili.com\r\nAccept: application/json\r\n";
  std::string cookie = a.cookieHeader();
  if (!cookie.empty()) headers += "Cookie: " + cookie + "\r\n";
}

bool getJson(const bili::Auth& a, const std::string& url, Json& out, std::string* err) {
  std::string headers;
  parseJsonHeaders(a, headers);
  HttpResult r;
  if (!builtinFetch(url, headers, 20, r, err)) return false;
  if (!jsonParse(r.body, out)) {
    if (err) *err = "接口返回不是 JSON";
    return false;
  }
  return true;
}

bool refreshWbiKeys(const bili::Auth& a, std::string* err) {
  Json j;
  if (!getJson(a, std::string(kApi) + "/x/web-interface/nav", j, err)) return false;
  const Json* d = j.get("data");
  const Json* wbi = d ? d->get("wbi_img") : nullptr;
  std::string img = wbi ? wbi->strOf("img_url") : "";
  std::string sub = wbi ? wbi->strOf("sub_url") : "";
  auto tail = [](std::string url) {
    auto slash = url.rfind('/');
    if (slash != std::string::npos) url = url.substr(slash + 1);
    auto dot = url.rfind('.');
    if (dot != std::string::npos) url = url.substr(0, dot);
    return url;
  };
  img = tail(img);
  sub = tail(sub);
  if (img.size() < 16 || sub.size() < 16) {
    if (err) *err = "nav 没有返回 wbi key";
    return false;
  }
  std::lock_guard<std::mutex> lock(g_keysMutex);
  g_keys.img = img;
  g_keys.sub = sub;
  g_keys.fetchedAt = static_cast<double>(time(nullptr));
  return true;
}

bool ensureWbiKeys(const bili::Auth& a, std::string* err) {
  {
    std::lock_guard<std::mutex> lock(g_keysMutex);
    if (!g_keys.img.empty() && time(nullptr) - g_keys.fetchedAt < 3600) return true;
  }
  return refreshWbiKeys(a, err);
}

std::string encodeQuery(const std::map<std::string, std::string>& params) {
  std::string out;
  for (const auto& kv : params) {
    if (!out.empty()) out += "&";
    out += urlEncode(kv.first) + "=" + urlEncode(kv.second);
  }
  return out;
}

std::string signedUrl(const std::string& path, std::map<std::string, std::string> params) {
  std::string img, sub;
  {
    std::lock_guard<std::mutex> lock(g_keysMutex);
    img = g_keys.img;
    sub = g_keys.sub;
  }
  params["wts"] = std::to_string(time(nullptr));
  std::string query = encodeQuery(params);
  std::string wrid = md5Hex(query + mixinKey(img + sub));
  return std::string(kApi) + path + "?" + query + "&w_rid=" + wrid;
}

double asDouble(const Json& j, const char* key) {
  const Json* v = j.get(key);
  if (!v) return 0;
  if (v->type == Json::NUM) return v->num;
  if (v->type == Json::STR) return atof(v->str.c_str());
  return 0;
}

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
      o.push_back(hex[c & 15]);
    }
  }
  return o;
}

std::string firstUrl(const Json& it) {
  std::string u = it.strOf("baseUrl");
  if (u.empty()) u = it.strOf("base_url");
  return u;
}

std::string firstBackup(const Json& it) {
  const Json* b = it.get("backupUrl");
  if (!b) b = it.get("backup_url");
  if (!b) return "";
  if (b->type == Json::STR) return b->str;
  if (b->isArr() && !b->arr.empty() && b->arr.front().type == Json::STR) return b->arr.front().str;
  return "";
}

struct VideoPick {
  const Json* item = nullptr;
  int codec = 0;
  int id = 0;
  int width = 0;
  int height = 0;
  double fps = 0;
  long long bandwidth = 0;
};

}  // namespace

bool parsePlayData(const Json& d, int qn, bool autoBitrate, PlayInfo& out, std::string* err) {
  out.duration = asDouble(d, "timelength") / 1000.0;
  int pickedCodec = 0;

  const Json* dash = d.get("dash");
  const Json* audios = dash ? dash->get("audio") : nullptr;
  const Json* videos = dash ? dash->get("video") : nullptr;
  if (videos && videos->isArr() && !videos->arr.empty()) {
    std::vector<VideoPick> picks;
    for (const Json& it : videos->arr) {
      VideoPick p;
      p.item = &it;
      p.codec = static_cast<int>(asDouble(it, "codecid"));
      p.id = static_cast<int>(asDouble(it, "id"));
      p.width = static_cast<int>(asDouble(it, "width"));
      p.height = static_cast<int>(asDouble(it, "height"));
      p.fps = asDouble(it, "frameRate");
      if (p.fps <= 0) p.fps = asDouble(it, "frame_rate");
      p.bandwidth = static_cast<long long>(asDouble(it, "bandwidth"));
      picks.push_back(p);
    }
    // RK3568 的 MPP：HEVC 硬解效率最好，AVC 次之，AV1 没有硬解。
    // 先按分辨率档位取不超过目标的最高 qn，再在同档内选最适合硬解的编码：
    // HEVC 8-bit > HEVC 10-bit > AVC > AV1。只有全部是 AV1 时才退回 AV1。
    const bool softDecode = getenv("BILIRGDS_SOFT_DECODE") != nullptr;
    auto codecScore = [softDecode](int codec, const std::string& codecs) -> int {
      if (softDecode) {
        // BananaOS: no V4L2/MPP; H.264 software decode is much cheaper than HEVC.
        if (codec == 7) return 100;   // AVC
        if (codec == 12) {
          if (codecs.find("hvc1.2") != std::string::npos ||
              codecs.find("hev1.2") != std::string::npos) return 40;  // Main10
          return 60;
        }
        if (codec == 13) return 10;   // AV1
        return 0;
      }
      if (codec == 12) {  // HEVC
        if (codecs.find("hvc1.2") != std::string::npos ||
            codecs.find("hev1.2") != std::string::npos) return 90;  // Main10
        return 100;
      }
      if (codec == 7) return 60;   // AVC
      if (codec == 13) return 10;  // AV1：无硬解，最后考虑
      return 0;
    };

    bool hasHardwareCodec = false;
    for (const auto& p : picks) {
      if (p.codec == 12 || p.codec == 7) {
        hasHardwareCodec = true;
        bool seen = false;
        for (int q : out.qns) if (q == p.id) { seen = true; break; }
        if (!seen) out.qns.push_back(p.id);
      }
    }
    std::sort(out.qns.begin(), out.qns.end(), std::greater<int>());
    // “自动”档：4K 流码率 >= 4Mbps 时降一档到 1080P60（源没有则 1080P/更低），
    // 因为这个码率段 4K60 HEVC 已经压不住 60fps。
    if (autoBitrate) {
      VideoPick best4k;
      int bs = -1;
      bool has4k = false;
      for (const auto& p : picks) {
        if (p.id != 120) continue;
        if (hasHardwareCodec && p.codec == 13) continue;
        int sc = codecScore(p.codec, p.item->strOf("codecs"));
        if (!has4k || sc > bs) { best4k = p; bs = sc; has4k = true; }
      }
      if (has4k && best4k.bandwidth >= 4000000) {
        logInfo("playurl auto: 4K bw=%.2fMbps >= 4Mbps, fallback to <=1080P60", best4k.bandwidth / 1e6);
        out.autoDowngraded = true;
        out.auto4kBandwidth = best4k.bandwidth;
        qn = 116;
      } else if (has4k) {
        logInfo("playurl auto: 4K bw=%.2fMbps < 4Mbps, keep 4K", best4k.bandwidth / 1e6);
      }
    }
    VideoPick best;
    bool found = false;
    int bestQn = -1;
    int bestScore = -1;
    for (const auto& p : picks) {
      if (hasHardwareCodec && p.codec == 13) continue;  // 有 AVC/HEVC 时不选无硬解的 AV1
      if (p.id > qn) continue;
      int sc = codecScore(p.codec, p.item->strOf("codecs"));
      if (p.id > bestQn || (p.id == bestQn && sc > bestScore)) {
        best = p;
        bestQn = p.id;
        bestScore = sc;
        found = true;
      }
    }
    if (!found) {
      // 请求的 qn 以下没有可用流，退回最高一档，再按编码打分。
      for (const auto& p : picks) {
        if (hasHardwareCodec && p.codec == 13) continue;
        int sc = codecScore(p.codec, p.item->strOf("codecs"));
        if (p.id > bestQn || (p.id == bestQn && sc > bestScore)) {
          best = p;
          bestQn = p.id;
          bestScore = sc;
          found = true;
        }
      }
    }
    if (found && best.item) {
      out.dash = true;
      out.videoUrl = firstUrl(*best.item);
      out.videoBackup = firstBackup(*best.item);
      out.codecs = best.item->strOf("codecs");
      out.width = best.width;
      out.height = best.height;
      out.fps = best.fps;
      out.qn = best.id;
      out.bandwidth = best.bandwidth;
      pickedCodec = best.codec;
    }
  }

  if (audios && audios->isArr() && !audios->arr.empty()) {
    const Json* best = nullptr;
    long long bestBand = -1;
    for (const Json& it : audios->arr) {
      long long band = static_cast<long long>(asDouble(it, "bandwidth"));
      const std::string codecs = it.strOf("codecs");
      if (codecs.find("flac") != std::string::npos) continue;
      if (band > bestBand) {
        bestBand = band;
        best = &it;
      }
    }
    if (best) {
      out.audioUrl = firstUrl(*best);
      out.audioBackup = firstBackup(*best);
      out.audioId = static_cast<int>(asDouble(*best, "id"));
    }
  }

  if (out.videoUrl.empty()) {
    const Json* durl = d.get("durl");
    if (durl && durl->isArr() && !durl->arr.empty()) {
      out.dash = false;
      out.videoUrl = durl->arr.front().strOf("url");
      out.duration = asDouble(durl->arr.front(), "length") / 1000.0;
    }
  }
  if (out.videoUrl.empty()) {
    if (err) *err = "没有可播放的视频流（可能需要登录或大会员）";
    return false;
  }

  // 1080P60 在 rkmpp-copy 回拷路径上跑不到 60fps，退回软解；另外 4K 也不走硬解。
  // rkmpp + dmabuf-wayland 已跑通 1080p60（0 丢帧）；4K 仍走软解。
  // 4K 也走 rkmpp（dmabuf 零拷贝）；AV1 没有硬解，退回软解。
  out.hwdec = pickedCodec != 13;
  logInfo("playurl pick codec=%s qn=%d %dx%d fps=%.1f hwdec=%d", out.codecs.c_str(), out.qn, out.width, out.height, out.fps, out.hwdec ? 1 : 0);
  if (out.duration <= 0) {
    if (const Json* d2 = d.get("dash")) out.duration = asDouble(*d2, "duration");
  }
  return true;
}

bool fetchPlayInfo(const bili::Auth& auth, const std::string& bvid, long long cid, int qn,
                   PlayInfo& out, std::string* err, bool autoBitrate) {
  out = PlayInfo{};
  if (bvid.empty() || cid <= 0) {
    if (err) *err = "缺少 bvid 或 cid";
    return false;
  }

  std::string localErr;
  bool signedReady = ensureWbiKeys(auth, &localErr);

  Json j;
  bool ok = false;
  if (signedReady) {
    std::map<std::string, std::string> p;
    p["bvid"] = bvid;
    p["cid"] = std::to_string(cid);
    p["qn"] = std::to_string(qn);
    p["fnver"] = "0";
    p["fnval"] = "4048";
    p["fourk"] = "1";
    p["platform"] = "pc";
    p["high_quality"] = "1";
    ok = getJson(auth, signedUrl("/x/player/wbi/playurl", p), j, &localErr);
  }
  if (!ok) {
    std::string url = std::string(kApi) + "/x/player/playurl?bvid=" + urlEncode(bvid) +
                      "&cid=" + std::to_string(cid) + "&qn=" + std::to_string(qn) +
                      "&fnver=0&fnval=4048&fourk=1&platform=pc&high_quality=1";
    ok = getJson(auth, url, j, &localErr);
  }
  if (!ok) {
    if (err) *err = localErr;
    return false;
  }
  int code = j.intOf("code", 0);
  if (code != 0) {
    if (err) *err = j.strOf("message", "取播放地址失败 " + std::to_string(code));
    logWarn("playurl code=%d msg=%s", code, j.strOf("message").c_str());
    return false;
  }
  const Json* d = j.get("data");
  if (!d) {
    if (err) *err = "播放接口没有 data";
    return false;
  }
  return parsePlayData(*d, qn, autoBitrate, out, err);
}


bool fetchPgcPlayInfo(const bili::Auth& auth, long long epId, int qn, PlayInfo& out,
                      std::string* err, bool autoBitrate) {
  out = PlayInfo{};
  if (epId <= 0) { if (err) *err = "缺少 ep_id"; return false; }
  const std::string url = std::string(kApi) + "/pgc/player/web/playurl?ep_id=" +
                          std::to_string(epId) + "&qn=" + std::to_string(qn) +
                          "&fnver=0&fnval=4048&fourk=1";
  Json j;
  if (!getJson(auth, url, j, err)) return false;
  int code = j.intOf("code", 0);
  if (code != 0) {
    if (err) *err = j.strOf("message", "番剧播放地址失败 " + std::to_string(code));
    return false;
  }
  const Json* r = j.get("result");
  if (!r) { if (err) *err = "番剧播放接口没有 result"; return false; }
  const Json* d = r;
  if (!d->get("dash")) {
    const Json* inner = d->get("result");
    if (inner && inner->get("dash")) d = inner;
  }
  return parsePlayData(*d, qn, autoBitrate, out, err);
}

}  // namespace duo
