#include "core.h"
#include "http.h"

#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <sys/wait.h>

#include <algorithm>
#include <atomic>
#include <unordered_map>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <mutex>
#include <thread>
#include <chrono>

namespace fq {

// ================================================================ 日志
namespace {
FILE* g_log = nullptr;
constexpr long kLogMaxBytes = 512 * 1024;
std::mutex g_logMutex;

void logWrite(const char* level, const char* fmt, va_list ap) {
  char msg[2048];
  vsnprintf(msg, sizeof(msg), fmt, ap);
  char line[2200];
  snprintf(line, sizeof(line), "[%s] %s\n", level, msg);
  std::lock_guard<std::mutex> lk(g_logMutex);
  if (g_log) {
    fputs(line, g_log);
    fflush(g_log);
  }
  fputs(line, stderr);
}
}  // namespace

void logInit(const std::string& dir) {
  std::string path = dir + "/bili-rg-ds-plus.log";
  struct stat st {};
  if (stat(path.c_str(), &st) == 0 && st.st_size > kLogMaxBytes) {
    std::string old = path + ".1";
    ::remove(old.c_str());
    ::rename(path.c_str(), old.c_str());
  }
  std::lock_guard<std::mutex> lk(g_logMutex);
  if (g_log) fclose(g_log);
  g_log = fopen(path.c_str(), "a");
}

void logInfo(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  logWrite("INFO", fmt, ap);
  va_end(ap);
}
void logWarn(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  logWrite("WARN", fmt, ap);
  va_end(ap);
}
void logError(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  logWrite("ERR", fmt, ap);
  va_end(ap);
}

// ================================================================ 路径
namespace {
std::string dirOf(const std::string& p) {
  size_t s = p.find_last_of('/');
  return s == std::string::npos ? std::string(".") : p.substr(0, s);
}
bool dirExists(const std::string& p) {
  struct stat st {};
  return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
void mkdirs(const std::string& p) {
  std::string cur;
  for (size_t i = 0; i < p.size(); ++i) {
    cur.push_back(p[i]);
    if (p[i] == '/' && cur.size() > 1) mkdir(cur.c_str(), 0755);
  }
  if (!p.empty()) mkdir(p.c_str(), 0755);
}
}  // namespace

Paths Paths::detect() {
  Paths p;
  char buf[4096];
  ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
  std::string exe = (n > 0) ? std::string(buf, static_cast<size_t>(n)) : ".";
  p.root = dirOf(exe);
  if (const char* env = getenv("BILIRGDS_ROOT")) {
    if (*env) p.root = env;
  } else if (const char* env = getenv("BILIMUSIC_ROOT")) {
    if (*env) p.root = env;
  }
  p.data = p.root + "/data";
  p.cache = p.root + "/cache";
  p.assets = p.root + "/assets";
  if (const char* env = getenv("BILIRGDS_DATA")) {
    if (*env) p.data = env;
  } else if (const char* env = getenv("BILIMUSIC_DATA")) {
    if (*env) p.data = env;
  }
  if (const char* env = getenv("BILIRGDS_CACHE")) {
    if (*env) p.cache = env;
  } else if (const char* env = getenv("BILIMUSIC_CACHE")) {
    if (*env) p.cache = env;
  }
  return p;
}

void Paths::ensure() const {
  mkdirs(root);
  mkdirs(data);
  mkdirs(cache);
  mkdirs(cache + "/covers");
}

// ================================================================ UTF-8
std::vector<uint32_t> utf8Decode(const std::string& s) {
  std::vector<uint32_t> out;
  out.reserve(s.size());
  size_t i = 0;
  while (i < s.size()) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    uint32_t cp = 0;
    int extra = 0;
    if (c < 0x80) {
      cp = c;
    } else if ((c & 0xE0) == 0xC0) {
      cp = c & 0x1F;
      extra = 1;
    } else if ((c & 0xF0) == 0xE0) {
      cp = c & 0x0F;
      extra = 2;
    } else if ((c & 0xF8) == 0xF0) {
      cp = c & 0x07;
      extra = 3;
    } else {
      ++i;  // 跳过非法字节
      continue;
    }
    if (i + static_cast<size_t>(extra) >= s.size()) break;
    bool good = true;
    for (int k = 1; k <= extra; ++k) {
      unsigned char cc = static_cast<unsigned char>(s[i + static_cast<size_t>(k)]);
      if ((cc & 0xC0) != 0x80) {
        good = false;
        break;
      }
      cp = (cp << 6) | (cc & 0x3F);
    }
    if (!good) {
      ++i;
      continue;
    }
    out.push_back(cp);
    i += static_cast<size_t>(extra) + 1;
  }
  return out;
}

std::string normalizeSymbols(const std::string& s) {
  std::vector<uint32_t> cps = utf8Decode(s);
  std::string out;
  out.reserve(s.size());
  for (uint32_t cp : cps) {
    // 数学字母数字（𝐀-𝐳 等 13 种字形）：按 52 个一组还原成 ASCII
    if (cp >= 0x1D400 && cp <= 0x1D6A3) {
      uint32_t k = (cp - 0x1D400) % 52;
      out.push_back(static_cast<char>(k < 26 ? 'A' + k : 'a' + (k - 26)));
      continue;
    }
    if (cp >= 0x1D7CE && cp <= 0x1D7FF) {  // 数学粗体/等宽数字
      out.push_back(static_cast<char>('0' + (cp - 0x1D7CE) % 10));
      continue;
    }
    if (cp >= 0xFF21 && cp <= 0xFF3A) {  // 全角大写
      out.push_back(static_cast<char>('A' + (cp - 0xFF21)));
      continue;
    }
    if (cp >= 0xFF41 && cp <= 0xFF5A) {  // 全角小写
      out.push_back(static_cast<char>('a' + (cp - 0xFF41)));
      continue;
    }
    if (cp >= 0xFF10 && cp <= 0xFF19) {  // 全角数字
      out.push_back(static_cast<char>('0' + (cp - 0xFF10)));
      continue;
    }
    // 零宽、软连字符、变体选择符、控制字符直接丢掉
    if (cp == 0x200B || cp == 0x200C || cp == 0x200D || cp == 0xFEFF || cp == 0x00AD ||
        (cp >= 0xFE00 && cp <= 0xFE0F) || cp < 0x20) {
      continue;
    }
    out += utf8Encode(cp);
  }
  return out;
}

std::string utf8Encode(uint32_t cp) {
  std::string s;
  if (cp < 0x80) {
    s.push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    s.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    s.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    s.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    s.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    s.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    s.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    s.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    s.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    s.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
  return s;
}

size_t utf8Length(const std::string& s) {
  size_t n = 0;
  for (size_t i = 0; i < s.size(); ++i) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if ((c & 0xC0) != 0x80) ++n;
  }
  return n;
}

std::string utf8Head(const std::string& s, size_t n) {
  return utf8Slice(s, 0, n);
}

std::string utf8Slice(const std::string& s, size_t start, size_t n) {
  size_t idx = 0;
  size_t begin = s.size();
  size_t end = s.size();
  for (size_t i = 0; i < s.size(); ++i) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if ((c & 0xC0) == 0x80) continue;
    if (idx == start) begin = i;
    if (idx == start + n) {
      end = i;
      break;
    }
    ++idx;
  }
  if (begin == s.size()) return "";
  if (end > s.size()) end = s.size();
  return s.substr(begin, end - begin);
}

std::string trim(const std::string& s) {
  size_t a = 0;
  size_t b = s.size();
  auto isWs = [](char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
  };
  while (a < b && isWs(s[a])) ++a;
  while (b > a && isWs(s[b - 1])) --b;
  return s.substr(a, b - a);
}

std::string lowerAscii(const std::string& s) {
  std::string o = s;
  for (auto& c : o) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return o;
}

bool startsWith(const std::string& s, const std::string& p) {
  return s.size() >= p.size() && s.compare(0, p.size(), p) == 0;
}
bool endsWith(const std::string& s, const std::string& p) {
  return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0;
}

std::string replaceAll(std::string s, const std::string& from, const std::string& to) {
  if (from.empty()) return s;
  size_t pos = 0;
  while ((pos = s.find(from, pos)) != std::string::npos) {
    s.replace(pos, from.size(), to);
    pos += to.size();
  }
  return s;
}

bool containsAsciiCase(const std::string& hay, const std::string& needle) {
  if (needle.empty()) return true;
  return lowerAscii(hay).find(lowerAscii(needle)) != std::string::npos;
}

std::string formatNumber(double v, int decimals) {
  char buf[64];
  snprintf(buf, sizeof(buf), "%.*f", decimals, v);
  return buf;
}

// ================================================================ JSON
namespace {
struct JsonParser {
  const char* p;
  const char* e;
  int depth = 0;
  bool overflow = false;

  void skipWs() {
    while (p < e) {
      char c = *p;
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
        ++p;
      } else if (c == '/' && p + 1 < e && p[1] == '/') {
        p += 2;
        while (p < e && *p != '\n') ++p;
      } else if (c == '/' && p + 1 < e && p[1] == '*') {
        p += 2;
        while (p + 1 < e && !(p[0] == '*' && p[1] == '/')) ++p;
        if (p + 1 < e) p += 2;
      } else {
        break;
      }
    }
  }

  void putUtf8(std::string& out, uint32_t cp) { out += utf8Encode(cp); }

  static int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  }

  bool parseString(std::string& out) {
    if (p >= e) return false;
    char q = *p;
    if (q != '"' && q != '\'') return false;
    ++p;
    out.clear();
    while (p < e) {
      char c = *p++;
      if (c == q) return true;
      if (c != '\\') {
        out.push_back(c);
        continue;
      }
      if (p >= e) return false;
      char esc = *p++;
      switch (esc) {
        case 'n': out.push_back('\n'); break;
        case 't': out.push_back('\t'); break;
        case 'r': out.push_back('\r'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case '/': out.push_back('/'); break;
        case '\\': out.push_back('\\'); break;
        case '"': out.push_back('"'); break;
        case '\'': out.push_back('\''); break;
        case 'u': {
          if (p + 4 > e) return false;
          int h0 = hexVal(p[0]), h1 = hexVal(p[1]), h2 = hexVal(p[2]), h3 = hexVal(p[3]);
          if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) return false;
          uint32_t cp = static_cast<uint32_t>(h0 << 12 | h1 << 8 | h2 << 4 | h3);
          p += 4;
          if (cp >= 0xD800 && cp <= 0xDBFF && p + 6 <= e && p[0] == '\\' && p[1] == 'u') {
            int g0 = hexVal(p[2]), g1 = hexVal(p[3]), g2 = hexVal(p[4]), g3 = hexVal(p[5]);
            if (g0 >= 0 && g1 >= 0 && g2 >= 0 && g3 >= 0) {
              uint32_t lo = static_cast<uint32_t>(g0 << 12 | g1 << 8 | g2 << 4 | g3);
              if (lo >= 0xDC00 && lo <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                p += 6;
              }
            }
          }
          putUtf8(out, cp);
          break;
        }
        default: out.push_back(esc); break;
      }
    }
    return false;
  }

  bool parseValue(Json& out) {
    if (++depth > 200) {
      overflow = true;
      return false;
    }
    skipWs();
    if (p >= e) {
      --depth;
      return false;
    }
    bool ok = false;
    char c = *p;
    if (c == '{') {
      ok = parseObject(out);
    } else if (c == '[') {
      ok = parseArray(out);
    } else if (c == '"' || c == '\'') {
      out.type = Json::STR;
      ok = parseString(out.str);
    } else if (c == 't' || c == 'f') {
      if (e - p >= 4 && strncmp(p, "true", 4) == 0) {
        out.type = Json::BOOL;
        out.b = true;
        p += 4;
        ok = true;
      } else if (e - p >= 5 && strncmp(p, "false", 5) == 0) {
        out.type = Json::BOOL;
        out.b = false;
        p += 5;
        ok = true;
      }
    } else if (c == 'n' || c == 'u') {
      if (e - p >= 4 && strncmp(p, "null", 4) == 0) {
        p += 4;
        out.type = Json::NUL;
        ok = true;
      } else if (e - p >= 9 && strncmp(p, "undefined", 9) == 0) {
        p += 9;
        out.type = Json::NUL;
        ok = true;
      }
    } else {
      char* endp = nullptr;
      std::string tmp(p, static_cast<size_t>(e - p));
      double v = strtod(tmp.c_str(), &endp);
      if (endp != tmp.c_str()) {
        out.type = Json::NUM;
        out.num = v;
        p += (endp - tmp.c_str());
        ok = true;
      }
    }
    --depth;
    return ok;
  }

  bool parseArray(Json& out) {
    out.type = Json::ARR;
    ++p;  // [
    for (;;) {
      skipWs();
      if (p >= e) return false;
      if (*p == ']') {
        ++p;
        return true;
      }
      Json v;
      if (!parseValue(v)) return false;
      out.arr.push_back(std::move(v));
      skipWs();
      if (p < e && *p == ',') {
        ++p;
        continue;
      }
      if (p < e && *p == ']') {
        ++p;
        return true;
      }
      return false;
    }
  }

  bool parseObject(Json& out) {
    out.type = Json::OBJ;
    ++p;  // {
    for (;;) {
      skipWs();
      if (p >= e) return false;
      if (*p == '}') {
        ++p;
        return true;
      }
      std::string key;
      if (*p == '"' || *p == '\'') {
        if (!parseString(key)) return false;
      } else {
        const char* s = p;
        while (p < e && *p != ':' && *p != ' ') ++p;
        key.assign(s, static_cast<size_t>(p - s));
      }
      skipWs();
      if (p >= e || *p != ':') return false;
      ++p;
      Json v;
      if (!parseValue(v)) return false;
      out.obj.emplace_back(std::move(key), std::move(v));
      skipWs();
      if (p < e && *p == ',') {
        ++p;
        continue;
      }
      if (p < e && *p == '}') {
        ++p;
        return true;
      }
      return false;
    }
  }
};
}  // namespace

bool jsonParse(const std::string& text, Json& out) {
  JsonParser ps{text.data(), text.data() + text.size()};
  out = Json{};
  if (!ps.parseValue(out)) return false;
  return !ps.overflow;
}

bool jsonParseAfterKey(const std::string& text, const std::string& key, Json& out) {
  size_t pos = text.find(key);
  if (pos == std::string::npos) return false;
  size_t start = text.find('{', pos);
  if (start == std::string::npos) return false;
  // 手工配对花括号，跳过字符串
  int depth = 0;
  bool inStr = false;
  bool esc = false;
  size_t i = start;
  for (; i < text.size(); ++i) {
    char c = text[i];
    if (inStr) {
      if (esc) {
        esc = false;
      } else if (c == '\\') {
        esc = true;
      } else if (c == '"') {
        inStr = false;
      }
      continue;
    }
    if (c == '"') {
      inStr = true;
    } else if (c == '{') {
      ++depth;
    } else if (c == '}') {
      --depth;
      if (depth == 0) {
        ++i;
        break;
      }
    }
  }
  if (depth != 0) return false;
  return jsonParse(text.substr(start, i - start), out);
}

const Json* Json::get(const char* key) const {
  if (type != OBJ) return nullptr;
  for (const auto& kv : obj) {
    if (kv.first == key) return &kv.second;
  }
  return nullptr;
}

const Json* Json::at(size_t i) const {
  if (type != ARR || i >= arr.size()) return nullptr;
  return &arr[i];
}

std::string Json::strOf(const char* key, const std::string& def) const {
  const Json* v = get(key);
  if (!v) return def;
  return v->strRaw(def);
}

std::string Json::strRaw(const std::string& def) const {
  if (type == STR) return str;
  if (type == NUM) return formatNumber(num, 0);
  if (type == BOOL) return b ? "true" : "false";
  return def;
}

double Json::numOf(const char* key, double def) const {
  const Json* v = get(key);
  if (!v) return def;
  if (v->type == NUM) return v->num;
  if (v->type == STR) return atof(v->str.c_str());
  return def;
}

int Json::intOf(const char* key, int def) const {
  return static_cast<int>(numOf(key, static_cast<double>(def)));
}

bool Json::boolOf(const char* key, bool def) const {
  const Json* v = get(key);
  if (!v) return def;
  if (v->type == BOOL) return v->b;
  if (v->type == NUM) return v->num != 0;
  return def;
}

namespace {
void dumpStr(std::string& o, const std::string& s) {
  o.push_back('"');
  for (char c : s) {
    switch (c) {
      case '"': o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n"; break;
      case '\r': o += "\\r"; break;
      case '\t': o += "\\t"; break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          char buf[8];
          snprintf(buf, sizeof(buf), "\\u%04x", c);
          o += buf;
        } else {
          o.push_back(c);
        }
    }
  }
  o.push_back('"');
}
void dumpValue(std::string& o, const Json& j, int indent, int level) {
  std::string pad = indent >= 0 ? std::string(static_cast<size_t>((level + 1) * indent), ' ') : "";
  std::string padEnd = indent >= 0 ? std::string(static_cast<size_t>(level * indent), ' ') : "";
  std::string nl = indent >= 0 ? "\n" : "";
  switch (j.type) {
    case Json::NUL: o += "null"; break;
    case Json::BOOL: o += j.b ? "true" : "false"; break;
    case Json::NUM: o += formatNumber(j.num, (j.num == std::floor(j.num)) ? 0 : 6); break;
    case Json::STR: dumpStr(o, j.str); break;
    case Json::ARR: {
      o += "[" + nl;
      for (size_t i = 0; i < j.arr.size(); ++i) {
        o += pad;
        dumpValue(o, j.arr[i], indent, level + 1);
        if (i + 1 < j.arr.size()) o += ",";
        o += nl;
      }
      o += padEnd + "]";
      break;
    }
    case Json::OBJ: {
      o += "{" + nl;
      for (size_t i = 0; i < j.obj.size(); ++i) {
        o += pad;
        dumpStr(o, j.obj[i].first);
        o += indent >= 0 ? ": " : ":";
        dumpValue(o, j.obj[i].second, indent, level + 1);
        if (i + 1 < j.obj.size()) o += ",";
        o += nl;
      }
      o += padEnd + "}";
      break;
    }
  }
}
}  // namespace

std::string Json::dump(int indent) const {
  std::string o;
  dumpValue(o, *this, indent, 0);
  return o;
}

// ================================================================ HTTP
namespace {
std::string g_ua =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
    "Chrome/120.0.0.0 Safari/537.36";
std::string g_cookie;
std::string g_curlPath;
bool g_curlChecked = false;

std::string shellQuote(const std::string& s) {
  std::string o = "'";
  for (char c : s) {
    if (c == '\'') {
      o += "'\\''";
    } else {
      o.push_back(c);
    }
  }
  o += "'";
  return o;
}

std::string readWholeFile(const std::string& path) {
  std::string out;
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return out;
  char buf[65536];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
  fclose(f);
  return out;
}

std::string sanitizeUrlForShell(const std::string& url) {
  // 只剔除控制字符：URL 随后会整体过 shellQuote（单引号包裹），
  // 所以 & ? = 这些必须原样保留 —— 封面/字体的签名参数就靠它们，
  // 早先在这里删 & 会把 ?lk3s=a&x-signature=b 拼成 a-signature=b，导致 403。
  std::string o;
  o.reserve(url.size());
  for (char c : url) {
    if (c == '\n' || c == '\r' || c == '\0') continue;
    o.push_back(c);
  }
  return o;
}
}  // namespace

void httpSetUserAgent(const std::string& ua) {
  if (!ua.empty()) g_ua = ua;
}
void httpSetCookie(const std::string& cookie) { g_cookie = cookie; }

void httpProbeTools() {
  static const char* kTools[] = {"/usr/bin/curl", "/bin/curl", "/usr/local/bin/curl",
                                 "/usr/bin/wget", "/bin/wget", "/usr/bin/busybox",
                                 "/bin/busybox", nullptr};
  bool any = false;
  for (int i = 0; kTools[i]; ++i) {
    if (access(kTools[i], X_OK) == 0) {
      logInfo("http tool found: %s", kTools[i]);
      any = true;
    }
  }
  if (!any) logError("no curl/wget/busybox found on PATH — 联网功能不可用");
}

static std::atomic<int> g_httpSeq{0};


HttpResult httpGet(const std::string& url, int timeoutSec) {
  HttpResult r;
  std::string err;
  // 全局 cookie（登录态）要给站点页面请求也带上：
  // 番茄对锁定章节只在登录态下才把正文渲染进 DOM。
  std::string headers;
  if (!g_cookie.empty()) headers += "Cookie: " + g_cookie + "\r\n";
  if (!builtinFetch(url, headers, timeoutSec, r, &err)) {
    logWarn("httpGet failed (%s) url=%.90s", err.c_str(), url.c_str());
  }
  return r;
}

bool httpDownload(const std::string& url, const std::string& path, int timeoutSec) {
  std::string err;
  if (builtinDownload(url, path, timeoutSec, &err)) return true;
  logWarn("httpDownload failed (%s) url=%.90s", err.c_str(), url.c_str());
  return false;
}




// ================================================================ TaskRunner
struct TaskRunner::Impl {
  std::vector<std::thread> workers;
  std::mutex m;
  std::condition_variable cv;
  std::deque<std::function<void()>> jobs;
  std::deque<std::function<void()>> mainCbs;
  std::atomic<bool> stop{false};
  std::atomic<int> alive{0};
  int nextId = 1;
};

TaskRunner::TaskRunner() : impl_(new Impl) {
  // 封面/漫画页是多张小图，串行下载会把首页拖到几十秒；开 3 个工作线程并发取图。
  const int kWorkers = 3;
  impl_->alive = kWorkers;
  for (int i = 0; i < kWorkers; ++i) {
    impl_->workers.emplace_back([this] {
      for (;;) {
        std::function<void()> job;
        {
          std::unique_lock<std::mutex> lk(impl_->m);
          impl_->cv.wait(lk, [this] { return impl_->stop || !impl_->jobs.empty(); });
          if (impl_->stop && impl_->jobs.empty()) break;
          job = std::move(impl_->jobs.front());
          impl_->jobs.pop_front();
        }
        // 任何一个任务抛异常都不能让 worker 线程悄悄退出；否则后续 detail/playurl
        // 永远排队，表现为“视频打不开、loading 转半圈停住”。
        try {
          job();
        } catch (const std::exception& e) {
          logInfo("task exception: %s", e.what());
        } catch (...) {
          logInfo("task exception: unknown");
        }
      }
      impl_->alive.fetch_sub(1);
    });
  }
}

TaskRunner::~TaskRunner() {
  join();
  delete impl_;
}

int TaskRunner::post(std::function<void()> job) {
  std::lock_guard<std::mutex> lk(impl_->m);
  int id = impl_->nextId++;
  impl_->jobs.push_back(std::move(job));
  impl_->cv.notify_one();
  return id;
}

int TaskRunner::postFront(std::function<void()> job) {
  std::lock_guard<std::mutex> lk(impl_->m);
  int id = impl_->nextId++;
  impl_->jobs.push_front(std::move(job));
  impl_->cv.notify_one();
  return id;
}

void TaskRunner::postMain(std::function<void()> fn) {
  std::lock_guard<std::mutex> lk(impl_->m);
  impl_->mainCbs.push_back(std::move(fn));
}

void TaskRunner::poll() {
  std::deque<std::function<void()>> cbs;
  {
    std::lock_guard<std::mutex> lk(impl_->m);
    cbs.swap(impl_->mainCbs);
  }
  for (auto& fn : cbs) fn();
}

int TaskRunner::pendingMain() const {
  std::lock_guard<std::mutex> lk(impl_->m);
  return static_cast<int>(impl_->mainCbs.size());
}

void TaskRunner::join(int timeoutMs) {
  if (impl_->workers.empty()) return;
  {
    std::lock_guard<std::mutex> lk(impl_->m);
    impl_->stop = true;
  }
  impl_->cv.notify_all();
  // 工作线程可能正卡在网络读写上，不能无限等：超时就 detach，让进程直接退。
  long waited = 0;
  while (impl_->alive.load() > 0) {
    if (waited >= timeoutMs) {
      for (auto& t : impl_->workers) {
        if (t.joinable()) t.detach();
      }
      impl_->workers.clear();
      logWarn("task runner join timeout, detach worker");
      return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    waited += 10;
  }
  for (auto& t : impl_->workers) {
    if (t.joinable()) t.join();
  }
  impl_->workers.clear();
}

// ================================================================ 时间
double nowSeconds() {
  struct timespec ts {};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) / 1e9;
}

std::string nowClockString() {
  time_t t = time(nullptr);
  struct tm tmv {};
  localtime_r(&t, &tmv);
  char buf[16];
  snprintf(buf, sizeof(buf), "%02d:%02d", tmv.tm_hour, tmv.tm_min);
  return buf;
}

}  // namespace fq

// ================================================================ 繁简转换
// Unihan kSimplifiedVariant 提取的高频映射，按 UTF-8 字符两两成对排列。
namespace fq {

static const char* kT2SPairs[] = {
    "㑯㑔㑳㑇㑶㐹㓨刾㘚㘎㜄㚯㜏㛣㠏㟆㥮㤘㩜㨫㩳㧐㩵擜㻽㻪䁻䀥䃮鿎䊷䌶䋙䌺䋚䌻䋹䌿䋻䌾䎱䎬䙡䙌䙰褵䜀䜧"
    "䝼䞍䥇䦂䥑鿏䥱䥾䦛䦶䦟䦷䯀䯅䰾鲃䱷䲣䱽䲝䲁鳚䲘鳤䴉鹮丟丢並并亂乱亞亚佇伫併并來来侖仑侶侣俁俣係系"
    "俔伣俠侠俥伡倀伥倆俩倈俫倉仓個个們们倫伦倲㑈偉伟偑㐽側侧偵侦偽伪傌㐷傑杰傖伧傘伞備备傢家傭佣傯偬"
    "傳传傴伛債债傷伤傾倾僂偻僅仅僉佥僑侨僕仆僞伪僥侥僨偾價价儀仪儁㑺儂侬億亿儈侩儉俭儐傧儔俦儕侪儘尽"
    "償偿優优儲储儷俪儸㑩儺傩儻傥儼俨兌兑兒儿兗兖內内兩两冊册冪幂凈净凍冻凜凛凱凯別别刪删剄刭則则剋克"
    "剎刹剗刬剛刚剝剥剮剐剴剀創创劃划劇剧劉刘劊刽劌刿劍剑劏㓥劑剂劚㔉勁劲動动務务勛勋勝胜勞劳勢势勩勚"
    "勱劢勵励勸劝勻匀匭匦匯汇匱匮區区協协卻却厙厍厠厕厭厌厲厉厴厣參参叄叁叢丛吒咤吳吴吶呐呂吕咼呙員员"
    "唄呗唚吣問问啓启啞哑啟启啢唡喎㖞喚唤喪丧喬乔單单喲哟嗆呛嗇啬嗊唝嗎吗嗚呜嗩唢嗶哔嘆叹嘍喽嘓啯嘔呕"
    "嘖啧嘗尝嘜唛嘩哗嘮唠嘯啸嘰叽嘵哓嘸呒嘽啴噁恶噓嘘噚㖊噝咝噠哒噥哝噦哕噯嗳噲哙噴喷噸吨噹当嚀咛嚇吓"
    "嚌哜嚕噜嚙啮嚦呖嚨咙嚮向嚲亸嚳喾嚴严嚶嘤囀啭囁嗫囂嚣囅冁囈呓囉啰囌苏囑嘱囪囱圇囵國国圍围園园圓圆"
    "圖图團团垵埯垻坝埡垭埰采執执堅坚堊垩堖垴堝埚堯尧報报場场塊块塋茔塏垲塒埘塗涂塢坞塤埙塵尘塹堑墊垫"
    "墜坠墮堕墳坟墶垯墻墙墾垦壇坛壋垱壓压壘垒壙圹壚垆壞坏壟垄壠垅壢坜壩坝壪塆壯壮壺壶壼壸壽寿夠够夢梦"
    "夥伙夾夹奐奂奧奥奩奁奪夺奬奖奮奋奼姹妝妆姍姗姦奸娛娱婁娄婦妇婭娅媧娲媯妫媰㛀媼媪媽妈嫗妪嫵妩嫻娴"
    "嫿婳嬀妫嬃媭嬈娆嬋婵嬌娇嬙嫱嬡嫒嬤嬷嬪嫔嬰婴嬸婶孋㛤孌娈孫孙學学孿孪宮宫寢寝實实寧宁審审寫写寬宽"
    "寯㝦寵宠寶宝將将專专尋寻對对導导尷尴屆届屍尸屓屃屜屉屢屡層层屨屦屬属岡冈峴岘島岛峽峡崍崃崗岗崢峥"
    "崬岽嵐岚嵾㟥嶁嵝嶄崭嶇岖嶔嵚嶗崂嶠峤嶢峣嶧峄嶨峃嶮崄嶴岙嶸嵘嶺岭嶼屿巋岿巒峦巔巅巰巯帥帅師师帳帐"
    "帶带幀帧幃帏幓㡎幗帼幘帻幟帜幣币幫帮幬帱幹干幺么幾几庫库廁厕廂厢廄厩廈厦廎庼廚厨廝厮廟庙廠厂廡庑"
    "廢废廣广廩廪廬庐廳厅弒弑弳弪張张強强彆别彈弹彌弥彎弯彙汇彞彝彠彟彥彦彲彨後后徑径從从徠徕復复徵征"
    "徹彻恆恒恥耻悅悦悞悮悵怅悶闷惡恶惱恼惲恽惻恻愛爱愜惬愨悫愴怆愷恺愾忾慄栗態态慍愠慘惨慚惭慟恸慣惯"
    "慤悫慪怄慫怂慮虑慳悭慶庆慺㥪憂忧憊惫憍㤭憐怜憑凭憒愦憖慭憚惮憤愤憫悯憮怃憲宪憶忆懇恳應应懌怿懍懔"
    "懞蒙懟怼懣懑懤㤽懧㤖懨恹懲惩懶懒懷怀懸悬懺忏懼惧懾慑戀恋戇戆戔戋戠只戧戗戩戬戰战戱戯戲戏戶户拋抛"
    "挩捝挾挟捨舍捫扪捲卷掃扫掄抡掆㧏掗挜掙挣掛挂採采揀拣揚扬換换揮挥損损搖摇搗捣搵揾搶抢摑掴摜掼摟搂"
    "摯挚摳抠摶抟摺折摻掺撈捞撏挦撐撑撓挠撝㧑撟挢撣掸撥拨撫抚撲扑撳揿撻挞撾挝撿捡擁拥擄掳擇择擊击擋挡"
    "擓㧟擔担據据擠挤擥㧛擬拟擯摈擰拧擱搁擲掷擴扩擷撷擺摆擻擞擼撸擽㧰擾扰攄摅攆撵攏拢攔拦攖撄攙搀攛撺"
    "攜携攝摄攢攒攣挛攤摊攪搅攬揽敗败敘叙敵敌數数斂敛斃毙斆敩斕斓斬斩斷断於于時时晉晋晝昼暈晕暉晖暘旸"
    "暢畅暫暂曄晔曆历曇昙曉晓曏向曖暧曠旷曨昽曬晒書书會会朧胧東东柵栅桿杆梔栀梘枧條条梟枭梲棁棄弃棖枨"
    "棗枣棟栋棡㭎棧栈棲栖棶梾椏桠椲㭏楊杨楓枫楨桢業业極极榪杩榮荣榲榅榿桤構构槍枪槤梿槧椠槨椁槮椮槳桨"
    "槶椢槼椝樁桩樂乐樅枞樓楼標标樞枢樢㭤樣样樫㭴樳桪樸朴樹树樺桦樿椫橈桡橋桥機机橢椭橫横檁檩檉柽檔档"
    "檜桧檟槚檢检檣樯檮梼檯台檳槟檸柠檻槛櫃柜櫓橹櫚榈櫛栉櫝椟櫞橼櫟栎櫥橱櫧槠櫨栌櫪枥櫫橥櫬榇櫱蘖櫳栊"
    "櫸榉櫻樱欄栏權权欏椤欒栾欖榄欞棂欽钦歐欧歟欤歡欢歲岁歷历歸归歿殁殘残殞殒殤殇殨㱮殫殚殮殓殯殡殰㱩"
    "殲歼殺杀殻壳殼壳毀毁毆殴毿毵氂牦氈毡氌氇氣气氫氢氬氩氳氲決决沒没沖冲況况洶汹浹浃涇泾涼凉淚泪淥渌"
    "淪沦淵渊淶涞淺浅渙涣減减渢沨渦涡測测渾浑湊凑湞浈湯汤溈沩準准溝沟溫温溮浉溳涢滄沧滅灭滌涤滎荥滬沪"
    "滯滞滲渗滷卤滸浒滻浐滾滚滿满漁渔漊溇漚沤漢汉漣涟漬渍漲涨漵溆漸渐漿浆潁颍潑泼潔洁潙沩潚㴋潛潜潤润"
    "潯浔潰溃潷滗潿涠澀涩澆浇澇涝澐沄澗涧澠渑澤泽澦滪澩泶澮浍澱淀澾㳠濁浊濃浓濄㳡濕湿濘泞濚溁濛蒙濜浕"
    "濟济濤涛濧㳔濫滥濰潍濱滨濺溅濼泺濾滤瀂澛瀅滢瀆渎瀇㲿瀉泻瀋沈瀏浏瀕濒瀘泸瀝沥瀟潇瀠潆瀦潴瀧泷瀨濑"
    "瀰㳽瀲潋瀾澜灃沣灄滠灑洒灕漓灘滩灝灏灡㳕灣湾灤滦灧滟災灾為为烏乌烴烃無无煉炼煒炜煙烟煢茕煥焕煩烦"
    "煬炀煱㶽熅煴熒荧熗炝熱热熲颎熾炽燁烨燈灯燒烧燙烫燜焖營营燦灿燭烛燴烩燶㶶燼烬燾焘爍烁爐炉爛烂爭争"
    "爲为爺爷爾尔牆墙牘牍牽牵犖荦犢犊犧牺狀状狹狭狽狈猙狰猶犹猻狲獁犸獄狱獅狮獎奖獨独獪狯獫猃獮狝獰狞"
    "獱㺍獲获獵猎獷犷獸兽獺獭獻献獼猕玀猡現现琺珐琿珲瑋玮瑒玚瑣琐瑤瑶瑩莹瑪玛瑲玱璉琏璡琎璣玑璦瑷璫珰"
    "璯㻅環环璵玙璸瑸璽玺瓊琼瓏珑瓔璎瓚瓒甌瓯產产産产畝亩畢毕畫画異异當当疇畴疊叠痙痉痾疴瘂痖瘋疯瘍疡"
    "瘓痪瘞瘗瘡疮瘧疟瘮瘆瘲疭瘺瘘瘻瘘療疗癆痨癇痫癉瘅癘疠癟瘪癢痒癤疖癥症癧疬癩癞癬癣癭瘿癮瘾癰痈癱瘫"
    "癲癫發发皚皑皰疱皸皲皺皱盜盗盞盏盡尽監监盤盘盧卢盪荡眥眦眾众睏困睜睁睞睐瞘眍瞜䁖瞞瞒瞭了瞶瞆瞼睑"
    "矇蒙矓眬矚瞩矯矫硃朱硜硁硤硖硨砗硯砚碩硕碭砀碸砜確确碼码碽䂵磑硙磚砖磠硵磣碜磧碛磯矶磽硗磾䃅礄硚"
    "礆硷礎础礙碍礦矿礪砺礫砾礬矾礱砻祿禄禍祸禎祯禕祎禡祃禦御禪禅禮礼禰祢禱祷禿秃秈籼稅税稈秆稏䅉稟禀"
    "種种稱称穀谷穇䅟穌稣積积穎颖穠秾穡穑穢秽穩稳穫获穭稆窩窝窪洼窮穷窯窑窵窎窶窭窺窥竄窜竅窍竇窦竈灶"
    "竊窃竪竖競竞筆笔筍笋筧笕筴䇲箋笺箏筝節节範范築筑篋箧篔筼篤笃篩筛篳筚簀箦簍篓簞箪簡简簣篑簫箫簹筜"
    "簽签簾帘籃篮籌筹籔䉤籙箓籛篯籜箨籟籁籠笼籤签籩笾籪簖籬篱籮箩籲吁粵粤糝糁糞粪糧粮糰团糲粝糴籴糶粜"
    "糹纟糾纠紀纪紂纣約约紅红紆纡紇纥紈纨紉纫紋纹納纳紐纽紓纾純纯紕纰紖纼紗纱紘纮紙纸級级紛纷紜纭紝纴"
    "紡纺紬䌷細细紱绂紲绁紳绅紵纻紹绍紺绀紼绋紿绐絀绌終终組组絅䌹絆绊絎绗結结絕绝絝绔絞绞絡络絢绚給给"
    "絨绒絰绖統统絲丝絳绛絶绝絹绢綁绑綃绡綆绠綈绨綉绣綌绤綏绥綐䌼經经綜综綞缍綠绿綢绸綣绻綫线綬绶維维"
    "綯绹綰绾綱纲網网綳绷綴缀綵䌽綸纶綹绺綺绮綻绽綽绰綾绫綿绵緄绲緇缁緊紧緋绯緑绿緒绪緓绬緔绱緗缃緘缄"
    "緙缂線缐緝缉緞缎締缔緡缗緣缘緦缌編编緩缓緬缅緯纬緱缑緲缈練练緶缏緹缇緻致緼缊縈萦縉缙縊缢縋缒縐绉"
    "縑缣縕缊縗缞縛缚縝缜縞缟縟缛縣县縧绦縫缝縭缡縮缩縱纵縲缧縳䌸縴纤縵缦縶絷縷缕縹缥總总績绩繃绷繅缫"
    "繆缪繒缯織织繕缮繚缭繞绕繡绣繢缋繩绳繪绘繫系繭茧繮缰繯缳繰缲繳缴繸䍁繹绎繼继繽缤繾缱繿䍀纇颣纈缬"
    "纊纩續续纍累纏缠纓缨纔才纖纤纘缵纜缆缽钵罃䓨罈坛罌罂罎坛罰罚罵骂罷罢羅罗羆罴羈羁羋芈羥羟義义習习"
    "翬翚翹翘翽翙耬耧耮耢聖圣聞闻聯联聰聪聲声聳耸聵聩聶聂職职聹聍聽听聾聋肅肃脅胁脈脉脛胫脫脱脹胀腎肾"
    "腖胨腡脶腦脑腫肿腳脚腸肠膃腽膋䒿膕腘膚肤膞䏝膠胶膩腻膽胆膾脍膿脓臇䐪臉脸臍脐臏膑臘腊臚胪臟脏臠脔"
    "臢臜臨临臺台與与興兴舉举舊旧艙舱艤舣艦舰艫舻艱艰艷艳芻刍苧苎茲兹荊荆莊庄莖茎莢荚莧苋華华萇苌萊莱"
    "萬万萴荝萵莴葉叶葒荭著着葤荮葦苇葯药葷荤蒓莼蒔莳蒞莅蒼苍蓀荪蓋盖蓮莲蓯苁蓴莼蓽荜蔔卜蔞蒌蔣蒋蔥葱"
    "蔦茑蔭荫蕁荨蕆蒇蕎荞蕒荬蕓芸蕕莸蕘荛蕢蒉蕩荡蕪芜蕭萧蕷蓣薀蕰薈荟薊蓟薌芗薑姜薔蔷薘荙薟莶薦荐薩萨"
    "薳䓕薴苧薵䓓薺荠藉借藍蓝藎荩藝艺藥药藪薮藭䓖藴蕴藶苈藹蔼藺蔺蘀萚蘄蕲蘆芦蘇苏蘊蕴蘋苹蘚藓蘞蔹蘢茏"
    "蘭兰蘺蓠蘿萝虆蔂處处虛虚虜虏號号虧亏虯虬蛺蛱蛻蜕蜆蚬蝕蚀蝟猬蝦虾蝸蜗螄蛳螞蚂螢萤螮䗖螻蝼螿螀蟄蛰"
    "蟈蝈蟎螨蟣虮蟬蝉蟯蛲蟲虫蟶蛏蟻蚁蠁蚃蠅蝇蠆虿蠐蛴蠑蝾蠟蜡蠣蛎蠨蟏蠱蛊蠶蚕蠻蛮衆众衊蔑術术衕同衚胡"
    "衛卫衝冲衹只袞衮裊袅裏里補补裝装製制複复褌裈褘袆褲裤褳裢褸褛褻亵襇裥襌褝襏袯襖袄襝裣襠裆襤褴襪袜"
    "襬䙓襯衬襲袭襴襕覆复見见覎觃規规覓觅視视覘觇覡觋覥觍覦觎親亲覬觊覯觏覲觐覷觑覺觉覽览覿觌觀观觴觞"
    "觶觯觸触訁讠訂订訃讣計计訊讯訌讧討讨訐讦訒讱訓训訕讪訖讫託讬記记訛讹訝讶訟讼訢䜣訣诀訥讷訩讻訪访"
    "設设許许訴诉訶诃診诊註注詁诂詆诋詎讵詐诈詒诒詔诏評评詖诐詗诇詘诎詛诅詞词詠咏詡诩詢询詣诣試试詩诗"
    "詫诧詬诟詭诡詮诠詰诘話话該该詳详詵诜詼诙詿诖誄诔誅诛誆诓誇夸誌志認认誑诳誒诶誕诞誘诱誚诮語语誠诚"
    "誡诫誣诬誤误誥诰誦诵誨诲說说説说誰谁課课誶谇誹诽誼谊誾訚調调諂谄諄谆談谈諉诿請请諍诤諏诹諑诼諒谅"
    "論论諗谂諛谀諜谍諝谞諞谝諢诨諤谔諦谛諧谐諫谏諭谕諮谘諱讳諳谙諶谌諷讽諸诸諺谚諼谖諾诺謀谋謁谒謂谓"
    "謄誊謅诌謊谎謎谜謐谧謔谑謖谡謗谤謙谦謚谥講讲謝谢謠谣謡谣謨谟謫谪謬谬謭谫謳讴謹谨謾谩證证譎谲譏讥"
    "譖谮識识譙谯譚谭譜谱譫谵譯译議议譴谴護护譸诪譼䛓譽誉譾谫讀读讅谉變变讋詟讌䜩讎雠讒谗讓让讕谰讖谶"
    "讜谠讞谳豈岂豎竖豐丰豬猪豶豮貓猫貙䝙貝贝貞贞貟贠負负財财貢贡貧贫貨货販贩貪贪貫贯責责貯贮貰贳貲赀"
    "貳贰貴贵貶贬買买貸贷貺贶費费貼贴貽贻貿贸賀贺賁贲賂赂賃赁賄贿賅赅資资賈贾賊贼賑赈賒赊賓宾賕赇賙赒"
    "賚赉賜赐賞赏賠赔賡赓賢贤賣卖賤贱賦赋賧赕質质賫赍賬账賭赌賰䞐賴赖賵赗賺赚賻赙購购賽赛賾赜贄贽贅赘"
    "贇赟贈赠贊赞贋赝贍赡贏赢贐赆贓赃贔赑贖赎贗赝贛赣贜赃赬赪趕赶趙赵趨趋趲趱跡迹踐践踴踊蹌跄蹕跸蹣蹒"
    "蹤踪蹺跷躂跶躉趸躊踌躋跻躍跃躎䟢躑踯躒跞躓踬躕蹰躚跹躡蹑躥蹿躦躜躪躏軀躯車车軋轧軌轨軍军軑轪軒轩"
    "軔轫軛轭軟软軤轷軫轸軲轱軸轴軹轵軺轺軻轲軼轶軾轼較较輅辂輇辁輈辀載载輊轾輒辄輓挽輔辅輕轻輛辆輜辎"
    "輝辉輞辋輟辍輥辊輦辇輩辈輪轮輬辌輯辑輳辏輸输輻辐輼辒輾辗輿舆轀辒轂毂轄辖轅辕轆辘轉转轍辙轎轿轔辚"
    "轟轰轡辔轢轹轤轳辦办辭辞辮辫辯辩農农迴回逕迳這这連连進进運运過过達达違违遙遥遜逊遞递遠远適适遲迟"
    "遷迁選选遺遗遼辽邁迈還还邇迩邊边邏逻邐逦郟郏郵邮鄆郓鄉乡鄒邹鄔邬鄖郧鄧邓鄭郑鄰邻鄲郸鄴邺鄶郐鄺邝"
    "酇酂酈郦醖酝醜丑醞酝醟蒏醫医醬酱醱酦釀酿釁衅釃酾釅酽釋释釐厘釒钅釓钆釔钇釕钌釗钊釘钉釙钋針针釣钓"
    "釤钐釧钏釩钒釵钗釷钍釹钕釺钎釾䥺鈀钯鈁钫鈃钘鈄钭鈈钚鈉钠鈍钝鈎钩鈐钤鈑钣鈒钑鈔钞鈕钮鈞钧鈣钙鈥钬"
    "鈦钛鈧钪鈮铌鈰铈鈳钶鈴铃鈷钴鈸钹鈹铍鈺钰鈽钸鈾铀鈿钿鉀钾鉅钜鉈铊鉉铉鉋铇鉍铋鉑铂鉕钷鉗钳鉚铆鉛铅"
    "鉞钺鉢钵鉤钩鉦钲鉨鿭鉬钼鉭钽鉶铏鉸铰鉺铒鉻铬鉿铪銀银銃铳銅铜銍铚銑铣銓铨銖铢銘铭銚铫銛铦銜衔銠铑"
    "銣铷銥铱銦铟銨铵銩铥銪铕銫铯銬铐銱铞銳锐銷销銹锈銻锑銼锉鋁铝鋃锒鋅锌鋇钡鋌铤鋏铗鋒锋鋙铻鋝锊鋟锓"
    "鋣铘鋤锄鋥锃鋦锔鋨锇鋩铓鋪铺鋭锐鋮铖鋯锆鋰锂鋱铽鋶锍鋸锯鋼钢錁锞錆锖錇锫錈锩錏铔錐锥錒锕錕锟錘锤"
    "錙锱錚铮錛锛錟锬錠锭錡锜錢钱錦锦錨锚錩锠錫锡錮锢錯错録录錳锰錶表錸铼鍀锝鍁锨鍃锪鍆钔鍇锴鍈锳鍋锅"
    "鍍镀鍔锷鍘铡鍚钖鍛锻鍠锽鍤锸鍥锲鍩锘鍬锹鍰锾鍵键鍶锶鍺锗鍾钟鎂镁鎄锿鎇镅鎊镑鎔镕鎖锁鎘镉鎛镈鎡镃"
    "鎢钨鎣蓥鎦镏鎧铠鎩铩鎪锼鎬镐鎮镇鎰镒鎲镋鎳镍鎵镓鎶鿔鎸镌鎿镎鏃镞鏇旋鏈链鏌镆鏍镙鏐镠鏑镝鏗铿鏘锵"
    "鏜镗鏝镘鏞镛鏟铲鏡镜鏢镖鏤镂鏨錾鏰镚鏵铧鏷镤鏹镪鏺䥽鏽锈鐃铙鐋铴鐐镣鐒铹鐓镦鐔镡鐘钟鐙镫鐝镢鐠镨"
    "鐥䦅鐦锎鐧锏鐨镄鐫镌鐮镰鐯䦃鐲镯鐳镭鐵铁鐶镮鐸铎鐺铛鐿镱鑄铸鑈鿭鑊镬鑌镔鑒鉴鑔镲鑕锧鑞镴鑠铄鑣镳"
    "鑥镥鑭镧鑰钥鑱镵鑲镶鑷镊鑹镩鑼锣鑽钻鑾銮鑿凿钁䦆钂镋長长門门閂闩閃闪閆闫閈闬閉闭開开閌闶閎闳閏闰"
    "閑闲間间閔闵閘闸閡阂閣阁閤合閥阀閨闺閩闽閫阃閬阆閭闾閱阅閲阅閶阊閹阉閻阎閼阏閽阍閾阈閿阌闃阒闆板"
    "闈闱闊阔闋阕闌阑闍阇闐阗闒阘闓闿闔阖闕阙闖闯關关闞阚闠阓闡阐闢辟闤阛闥闼阪坂陘陉陝陕陣阵陰阴陳陈"
    "陸陆陽阳隉陧隊队階阶隕陨際际隨随險险隯陦隱隐隴陇隸隶隻只雋隽雖虽雙双雛雏雜杂雞鸡離离難难雲云電电"
    "霢霡霧雾霽霁靂雳靄霭靆叇靈灵靉叆靚靓靜静靦䩄靨靥鞏巩鞝绱鞦秋鞽鞒韁缰韃鞑韆千韉鞯韋韦韌韧韍韨韓韩"
    "韙韪韜韬韞韫韻韵響响頁页頂顶頃顷項项順顺頇顸須须頊顼頌颂頎颀頏颃預预頑顽頒颁頓顿頗颇領领頜颌頡颉"
    "頤颐頦颏頭头頮颒頰颊頲颋頴颕頷颔頸颈頹颓頻频頽颓顆颗題题額额顎颚顏颜顒颙顓颛顔颜願愿顙颡顛颠類类"
    "顢颟顥颢顧顾顫颤顬颥顯显顰颦顱颅顳颞顴颧風风颭飐颮飑颯飒颱台颳刮颶飓颸飔颺飏颻飖颼飕飀飗飄飘飆飙"
    "飈飚飛飞飠饣飢饥飣饤飥饦飩饨飪饪飫饫飭饬飯饭飲饮飴饴飼饲飽饱飾饰飿饳餃饺餄饸餅饼餉饷養养餌饵餎饹"
    "餏饻餑饽餒馁餓饿餕馂餖饾餘余餚肴餛馄餜馃餞饯餡馅館馆餱糇餳饧餶馉餷馇餺馎餼饩餾馏餿馊饁馌饃馍饅馒"
    "饈馐饉馑饊馓饋馈饌馔饑饥饒饶饗飨饜餍饞馋饢馕馬马馭驭馮冯馱驮馳驰馴驯馹驲駁驳駐驻駑驽駒驹駔驵駕驾"
    "駘骀駙驸駛驶駝驼駟驷駡骂駢骈駭骇駰骃駱骆駸骎駿骏騁骋騂骍騅骓騌骔騍骒騎骑騏骐騖骛騙骗騤骙騧䯄騫骞"
    "騭骘騮骝騰腾騶驺騷骚騸骟騾骡驀蓦驁骜驂骖驃骠驄骢驅驱驊骅驌骕驍骁驏骣驕骄驗验驚惊驛驿驟骤驢驴驤骧"
    "驥骥驦骦驪骊驫骉骯肮髏髅髒脏體体髕髌髖髋髮发鬆松鬍胡鬚须鬢鬓鬥斗鬧闹鬩阋鬮阄鬱郁鬹鬶魎魉魘魇魚鱼"
    "魛鱽魢鱾魨鲀魯鲁魴鲂魷鱿魺鲄鮁鲅鮃鲆鮊鲌鮋鲉鮍鲏鮎鲇鮐鲐鮑鲍鮒鲋鮓鲊鮗鿴鮚鲒鮜鲘鮝鲞鮞鲕鮣䲟鮦鲖"
    "鮪鲔鮫鲛鮭鲑鮮鲜鮳鲓鮶鲪鮺鲝鯀鲧鯁鲠鯇鲩鯉鲤鯊鲨鯒鲬鯔鲻鯕鲯鯖鲭鯗鲞鯛鲷鯝鲴鯡鲱鯢鲵鯤鲲鯧鲳鯨鲸"
    "鯪鲮鯫鲰鯰鲶鯴鲺鯷鳀鯽鲫鯿鳊鰁鳈鰂鲗鰃鳂鰆䲠鰈鲽鰉鳇鰌䲡鰍鳅鰏鲾鰐鳄鰒鳆鰓鳃鰛鳁鰜鳒鰟鳑鰠鳋鰣鲥"
    "鰥鳏鰧䲢鰨鳎鰩鳐鰭鳍鰮鳁鰱鲢鰲鳌鰳鳓鰵鳘鰷鲦鰹鲣鰺鲹鰻鳗鰼鳛鰾鳔鱂鳉鱅鳙鱈鳕鱉鳖鱒鳟鱔鳝鱖鳜鱗鳞"
    "鱘鲟鱝鲼鱟鲎鱠鲙鱣鳣鱤鳡鱧鳢鱨鲿鱭鲚鱯鳠鱷鳄鱸鲈鱺鲡鳥鸟鳧凫鳩鸠鳬凫鳲鸤鳳凤鳴鸣鳶鸢鳾䴓鴆鸩鴇鸨"
    "鴉鸦鴒鸰鴕鸵鴛鸳鴝鸲鴞鸮鴟鸱鴣鸪鴦鸯鴨鸭鴯鸸鴰鸹鴴鸻鴷䴕鴻鸿鴿鸽鵁䴔鵂鸺鵃鸼鵐鹀鵑鹃鵒鹆鵓鹁鵜鹈"
    "鵝鹅鵠鹄鵡鹉鵪鹌鵬鹏鵮鹐鵯鹎鵲鹊鵷鹓鵾鹍鶄䴖鶇鸫鶉鹑鶊鹒鶓鹋鶖鹙鶘鹕鶚鹗鶡鹖鶥鹛鶩鹜鶪䴗鶬鸧鶯莺"
    "鶲鹟鶴鹤鶹鹠鶺鹡鶻鹘鶼鹣鷀鹚鷁鹢鷂鹞鷄鸡鷈䴘鷉䴘鷊鹝鷓鹧鷖鹥鷗鸥鷙鸷鷚鹨鷥鸶鷦鹪鷫鹔鷯鹩鷲鹫鷳鹇"
    "鷸鹬鷹鹰鷺鹭鷽鸴鸂㶉鸇鹯鸊䴙鸌鹱鸏鹲鸕鸬鸘鹴鸚鹦鸛鹳鸝鹂鸞鸾鹵卤鹹咸鹺鹾鹼硷鹽盐麗丽麥麦麩麸麯曲"
    "麴麹麵面麼么麽么黃黄黌黉點点黨党黲黪黴霉黶黡黷黩黽黾黿鼋鼂鼌鼉鼍鼕冬鼴鼹齊齐齋斋齏齑齒齿齔龀齕龁"
    "齗龂齙龅齜龇齟龃齠龆齡龄齣出齦龈齪龊齬龉齲龋齶腭齷龌龍龙龎厐龐庞龑䶮龔龚龕龛龜龟鿁䜤鿐䲤鿓鿒鿠鿟"
    "鿳鿸"
};

std::string toSimplified(const std::string& s) {
  bool ascii = true;
  for (unsigned char ch : s) {
    if (ch >= 0x80) { ascii = false; break; }
  }
  if (ascii || s.empty()) return s;
  static const std::unordered_map<uint32_t, uint32_t>* table = [] {
    auto* t = new std::unordered_map<uint32_t, uint32_t>();
    for (const char* part : kT2SPairs) {
      auto cps = fq::utf8Decode(part);
      for (size_t i = 0; i + 1 < cps.size(); i += 2) (*t)[cps[i]] = cps[i + 1];
    }
    return t;
  }();
  auto cps = fq::utf8Decode(s);
  bool changed = false;
  for (auto& cp : cps) {
    auto it = table->find(cp);
    if (it != table->end()) {
      cp = it->second;
      changed = true;
    }
  }
  if (!changed) return s;
  std::string out;
  out.reserve(s.size());
  for (uint32_t cp : cps) out += fq::utf8Encode(cp);
  return out;
}

}  // namespace fq
