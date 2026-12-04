// danmaku.cpp —— B 站 XML 弹幕解析与 ASS 生成
#include "danmaku.h"

#include <zlib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "core.h"
#include "http.h"

namespace duo {
namespace {

bool inflateData(const unsigned char* data, size_t n, int windowBits, std::string& out) {
  z_stream zs{};
  if (inflateInit2(&zs, windowBits) != Z_OK) return false;
  zs.next_in = const_cast<Bytef*>(data);
  zs.avail_in = static_cast<uInt>(n);
  unsigned char buf[16384];
  int rc = Z_OK;
  while (rc != Z_STREAM_END) {
    zs.next_out = buf;
    zs.avail_out = sizeof(buf);
    rc = inflate(&zs, Z_NO_FLUSH);
    if (rc != Z_OK && rc != Z_STREAM_END) break;
    out.append(reinterpret_cast<char*>(buf), sizeof(buf) - zs.avail_out);
    if (zs.avail_in == 0 && rc != Z_STREAM_END) break;
  }
  inflateEnd(&zs);
  return rc == Z_STREAM_END;
}

std::string unescapeXml(const std::string& s) {
  std::string o;
  o.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] != '&') {
      o.push_back(s[i]);
      continue;
    }
    size_t semi = s.find(';', i + 1);
    if (semi == std::string::npos) {
      o.push_back('&');
      continue;
    }
    std::string e = s.substr(i + 1, semi - i - 1);
    if (e == "amp") o.push_back('&');
    else if (e == "lt") o.push_back('<');
    else if (e == "gt") o.push_back('>');
    else if (e == "quot") o.push_back('"');
    else if (e == "apos") o.push_back('\'');
    else if (!e.empty() && e[0] == '#') {
      int cp = 0;
      if (e.size() > 1 && (e[1] == 'x' || e[1] == 'X'))
        cp = static_cast<int>(strtol(e.c_str() + 2, nullptr, 16));
      else
        cp = atoi(e.c_str() + 1);
      if (cp > 0 && cp < 0x80) {
        o.push_back(static_cast<char>(cp));
      } else if (cp >= 0x80) {
        // UTF-8 编码
        if (cp < 0x800) {
          o.push_back(static_cast<char>(0xC0 | (cp >> 6)));
          o.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
          o.push_back(static_cast<char>(0xE0 | (cp >> 12)));
          o.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
          o.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
          o.push_back(static_cast<char>(0xF0 | (cp >> 18)));
          o.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
          o.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
          o.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
      }
    } else {
      o.append(s, i, semi - i + 1);
    }
    i = semi;
  }
  return o;
}

std::vector<std::string> split(const std::string& s, char sep) {
  std::vector<std::string> out;
  size_t p = 0;
  while (p <= s.size()) {
    size_t q = s.find(sep, p);
    if (q == std::string::npos) q = s.size();
    out.push_back(s.substr(p, q - p));
    p = q + 1;
  }
  return out;
}

std::string assTime(double sec) {
  if (sec < 0) sec = 0;
  int cs = static_cast<int>(sec * 100.0 + 0.5);
  int h = cs / 360000;
  cs %= 360000;
  int m = cs / 6000;
  cs %= 6000;
  int s = cs / 100;
  cs %= 100;
  char buf[32];
  snprintf(buf, sizeof(buf), "%d:%02d:%02d.%02d", h, m, s, cs);
  return buf;
}

std::string assText(std::string s) {
  for (char& c : s) {
    if (c == '{' || c == '}') c = '(';
    if (c == '\\') c = '/';
    if (c == '\n' || c == '\r' || c == '\t') c = ' ';
  }
  return s;
}

// 粗略估算文本像素宽：CJK 按 1em，ASCII 按 0.55em
int textWidth(const std::string& s, int px) {
  int units = 0;
  for (unsigned char c : s) {
    if (c < 0x80) units += (c < 0x20 ? 0 : 55);
    else if ((c & 0xC0) != 0x80) units += 100;
  }
  return std::max(24, units * px / 100);
}

}  // namespace

bool fetchDanmaku(long long cid, std::vector<DanmakuItem>& out, std::string& err) {
  out.clear();
  if (cid <= 0) {
    err = "没有 cid";
    return false;
  }
  std::string url = "https://comment.bilibili.com/" + std::to_string(cid) + ".xml";
  std::string headers =
      "Referer: https://www.bilibili.com/\r\n"
      "User-Agent: Mozilla/5.0 (X11; Linux aarch64) AppleWebKit/537.36 Chrome/131.0.0.0 "
      "Safari/537.36\r\n";
  fq::HttpResult r;
  std::string e;
  if (!fq::builtinFetch(url, headers, 15, r, &e)) {
    err = e.empty() ? "弹幕网络失败" : e;
    return false;
  }
  if (r.status < 200 || r.status >= 300 || r.body.empty()) {
    err = "弹幕接口 HTTP " + std::to_string(r.status);
    return false;
  }
  std::string xml;
  if (r.body[0] == '<') {
    xml = r.body;
  } else {
    bool ok = inflateData(reinterpret_cast<const unsigned char*>(r.body.data()), r.body.size(),
                          -MAX_WBITS, xml);
    if (!ok || xml.empty()) {
      xml.clear();
      ok = inflateData(reinterpret_cast<const unsigned char*>(r.body.data()), r.body.size(),
                       MAX_WBITS + 16, xml);
    }
    if (!ok || xml.empty()) {
      err = "弹幕解压失败";
      return false;
    }
  }
  size_t p = 0;
  while (true) {
    size_t d = xml.find("<d p=\"", p);
    if (d == std::string::npos) break;
    d += 6;
    size_t q = xml.find('"', d);
    if (q == std::string::npos) break;
    std::string attr = xml.substr(d, q - d);
    size_t gt = xml.find('>', q);
    if (gt == std::string::npos) break;
    size_t end = xml.find("</d>", gt + 1);
    if (end == std::string::npos) break;
    std::string text = unescapeXml(xml.substr(gt + 1, end - gt - 1));
    p = end + 4;
    if (text.empty()) continue;
    std::vector<std::string> f = split(attr, ',');
    if (f.size() < 4) continue;
    DanmakuItem it;
    it.t = atof(f[0].c_str());
    it.mode = atoi(f[1].c_str());
    it.size = atoi(f[2].c_str());
    it.color = atoi(f[3].c_str());
    if (it.t < 0 || it.mode < 1 || it.mode > 5) continue;
    if (it.size <= 0) it.size = 25;
    it.text = text;
    out.push_back(std::move(it));
    if (out.size() >= 4000) break;
  }
  if (out.empty()) {
    err = "没有弹幕";
    return false;
  }
  std::stable_sort(out.begin(), out.end(),
                   [](const DanmakuItem& a, const DanmakuItem& b) { return a.t < b.t; });
  return true;
}

bool writeDanmakuAss(const std::string& path, const std::vector<DanmakuItem>& items,
                     int areaPercent, std::string& err) {
  if (items.empty()) {
    err = "没有弹幕";
    return false;
  }
  FILE* fp = fopen(path.c_str(), "wb");
  if (!fp) {
    err = "打开弹幕文件失败";
    return false;
  }
  fprintf(fp,
          "[Script Info]\n"
          "ScriptType: v4.00+\n"
          "PlayResX: 1920\n"
          "PlayResY: 1080\n"
          "WrapStyle: 2\n"
          "ScaledBorderAndShadow: yes\n"
          "\n"
          "[V4+ Styles]\n"
          "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, "
          "BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, "
          "BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding\n"
          "Style: D, WenQuanYi Micro Hei, 54, &H00FFFFFF, &H00FFFFFF, &H00000000, &H80000000, 0, 0, 0, "
          "0, 100, 100, 0, 0, 1, 3, 1, 7, 0, 0, 0, 1\n"
          "\n"
          "[Events]\n"
          "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n");
  areaPercent = std::clamp(areaPercent, 10, 100);
  const int areaH = 1080 * areaPercent / 100;
  const int lanes = std::max(1, (areaH - 20) / 58);
  std::vector<double> scrollFree(lanes, 0.0), topFree(lanes, 0.0), bottomFree(lanes, 0.0);
  for (const auto& it : items) {
    int px = std::clamp(it.size * 2, 30, 60);
    std::string text = assText(it.text);
    if (text.empty()) continue;
    int bgr = ((it.color & 0xFF) << 16) | (it.color & 0xFF00) | ((it.color >> 16) & 0xFF);
    char head[128];
    if (it.mode <= 3) {
      int lane = 0;
      for (int i = 0; i < lanes; ++i) {
        if (scrollFree[i] <= it.t) { lane = i; break; }
        if (scrollFree[i] < scrollFree[lane]) lane = i;
      }
      int w = textWidth(text, px);
      int y = 26 + lane * 58;
      double dur = std::max(6.0, (1920.0 + w) / 420.0);
      scrollFree[lane] = it.t + dur;
      snprintf(head, sizeof(head),
               "{\\an7\\move(1920,%d,%d,%d)\\fs%d\\c&H%06X&\\bord2\\shad0}", y, -w, y, px, bgr);
      fprintf(fp, "Dialogue: 0,%s,%s,D,,0,0,0,,%s%s\n", assTime(it.t).c_str(),
              assTime(it.t + dur).c_str(), head, text.c_str());
    } else {
      bool top = it.mode == 5;
      auto& freev = top ? topFree : bottomFree;
      int lane = 0;
      for (int i = 0; i < lanes; ++i) {
        if (freev[i] <= it.t) { lane = i; break; }
        if (freev[i] < freev[lane]) lane = i;
      }
      freev[lane] = it.t + 4.0;
      int y = top ? (60 + lane * 56) : (areaH - 40 - lane * 56);
      if (y < 40) y = 40 + lane * 20;
      snprintf(head, sizeof(head), "{\\an%d\\pos(960,%d)\\fs%d\\c&H%06X&\\bord2\\shad0}",
               top ? 8 : 2, y, px, bgr);
      fprintf(fp, "Dialogue: 0,%s,%s,D,,0,0,0,,%s%s\n", assTime(it.t).c_str(),
              assTime(it.t + 4.0).c_str(), head, text.c_str());
    }
  }
  fclose(fp);
  return true;
}

}  // namespace duo
