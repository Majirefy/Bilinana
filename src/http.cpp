#include "http.h"

#include <fcntl.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include <cstdlib>
#include <cerrno>

#include "core.h"

namespace fq {
namespace {

std::string g_caFile;

struct Url {
  bool https = true;
  std::string host;
  std::string port;
  std::string path;
};

bool parseUrl(const std::string& url, Url& u) {
  size_t p = url.find("://");
  if (p == std::string::npos) return false;
  u.https = (url.compare(0, p, "https") == 0);
  size_t s = p + 3;
  size_t e = url.find('/', s);
  std::string hp = url.substr(s, e == std::string::npos ? std::string::npos : e - s);
  u.path = (e == std::string::npos) ? "/" : url.substr(e);
  size_t c = hp.find(':');
  if (c != std::string::npos) {
    u.host = hp.substr(0, c);
    u.port = hp.substr(c + 1);
  } else {
    u.host = hp;
    u.port = u.https ? "443" : "80";
  }
  return !u.host.empty();
}


bool isIpLiteral(const std::string& h) {
  struct in_addr a {};
  return inet_pton(AF_INET, h.c_str(), &a) == 1;
}

// 静态链接的 glibc 无法加载 libnss_dns.so.2，getaddrinfo() 在精简系统上必然
// 返回 EAI_SYSTEM（日志里就是 "dns: System error"）。所以自己查 /etc/resolv.conf
// 并用 UDP 53 直接问 A 记录，完全不依赖 NSS。
void resolvers(std::vector<std::string>& out) {
  static const char* kFiles[] = {"/etc/resolv.conf", "/run/resolv.conf", "/tmp/resolv.conf",
                                 "/etc/resolv.conf.head", nullptr};
  FILE* f = nullptr;
  for (int i = 0; kFiles[i] && !f; ++i) {
    f = fopen(kFiles[i], "r");
    if (f) logInfo("dns: reading %s", kFiles[i]);
  }
  if (f) {
    char line[256];
    while (fgets(line, sizeof line, f)) {
      if (strncmp(line, "nameserver", 10) != 0) continue;
      char* p = line + 10;
      while (*p == ' ' || *p == '\t') ++p;
      std::string s;
      while (*p && *p != '\n' && *p != '\r' && *p != ' ' && *p != '#') s += *p++;
      if (!s.empty()) out.push_back(s);
    }
    fclose(f);
  }
  out.push_back("127.0.0.1");
  out.push_back("8.8.8.8");
  out.push_back("114.114.114.114");
}

bool dnsQuery(const std::string& server, const std::string& host, int timeoutSec,
              std::string& ip) {
  unsigned char q[512];
  size_t n = 0;
  uint16_t id = static_cast<uint16_t>(::getpid() ^ (host.size() * 31));
  q[n++] = static_cast<unsigned char>(id >> 8);
  q[n++] = static_cast<unsigned char>(id & 0xff);
  q[n++] = 0x01;  // recursion desired
  q[n++] = 0x00;
  q[n++] = 0; q[n++] = 1;  // QDCOUNT
  for (int i = 0; i < 6; ++i) q[n++] = 0;
  for (size_t i = 0; i < host.size();) {
    size_t dot = host.find('.', i);
    if (dot == std::string::npos) dot = host.size();
    size_t len = dot - i;
    if (len == 0 || len > 63 || n + len + 2 > sizeof q) return false;
    q[n++] = static_cast<unsigned char>(len);
    memcpy(q + n, host.data() + i, len);
    n += len;
    i = dot + 1;
  }
  q[n++] = 0;
  q[n++] = 0; q[n++] = 1;  // A
  q[n++] = 0; q[n++] = 1;  // IN

  int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0) return false;
  struct sockaddr_in sa {};
  sa.sin_family = AF_INET;
  sa.sin_port = htons(53);
  if (inet_pton(AF_INET, server.c_str(), &sa.sin_addr) != 1) {
    ::close(fd);
    return false;
  }
  if (::sendto(fd, q, n, 0, reinterpret_cast<struct sockaddr*>(&sa), sizeof sa) < 0) {
    ::close(fd);
    return false;
  }
  struct pollfd pfd {};
  pfd.fd = fd;
  pfd.events = POLLIN;
  bool got = false;
  if (::poll(&pfd, 1, timeoutSec * 1000) > 0) {
    unsigned char r[1024];
    ssize_t rn = ::recvfrom(fd, r, sizeof r, 0, nullptr, nullptr);
    if (rn > 12 && r[0] == q[0] && r[1] == q[1]) {
      size_t off = 12;
      // 跳过 question（可能带压缩指针）
      while (off < static_cast<size_t>(rn) && r[off] != 0) {
        if ((r[off] & 0xc0) == 0xc0) {
          off += 1;
          break;
        }
        off += static_cast<size_t>(r[off]) + 1;
      }
      off += 1 + 4;
      int ancount = (r[6] << 8) | r[7];
      for (int i = 0; i < ancount && off + 12 <= static_cast<size_t>(rn); ++i) {
        if ((r[off] & 0xc0) == 0xc0) {
          off += 2;
        } else {
          while (off < static_cast<size_t>(rn) && r[off] != 0) off += static_cast<size_t>(r[off]) + 1;
          off += 1;
        }
        if (off + 10 > static_cast<size_t>(rn)) break;
        int type = (r[off] << 8) | r[off + 1];
        int rdlen = (r[off + 8] << 8) | r[off + 9];
        off += 10;
        if (type == 1 && rdlen == 4 && off + 4 <= static_cast<size_t>(rn)) {
          char buf[16];
          snprintf(buf, sizeof buf, "%u.%u.%u.%u", r[off], r[off + 1], r[off + 2], r[off + 3]);
          ip = buf;
          got = true;
          break;
        }
        off += static_cast<size_t>(rdlen);
      }
    }
  }
  ::close(fd);
  return got;
}

std::mutex g_dnsMutex;
std::map<std::string, std::string> g_dnsCache;
std::string g_lastGood;

bool resolveHost(const std::string& host, int timeoutSec, std::string& ip, std::string* err) {
  {
    std::lock_guard<std::mutex> lk(g_dnsMutex);
    auto it = g_dnsCache.find(host);
    if (it != g_dnsCache.end()) {
      ip = it->second;
      return true;
    }
  }
  if (timeoutSec > 2) timeoutSec = 2;  // 每个 DNS 服务器最多等 2 秒，别让失败的服务器拖死
  if (isIpLiteral(host)) {
    ip = host;
    return true;
  }
  std::vector<std::string> list;
  resolvers(list);
  // 上次成功的服务器优先，避免每次都要先等 127.0.0.1 / 8.8.8.8 超时
  if (!g_lastGood.empty()) {
    for (size_t i = 0; i < list.size(); ++i) {
      if (list[i] == g_lastGood) {
        std::string tmp = list[0];
        list[0] = list[i];
        list[i] = tmp;
        break;
      }
    }
  }
  for (const std::string& srv : list) {
    if (dnsQuery(srv, host, timeoutSec, ip)) {
      logInfo("dns: %s -> %s (via %s)", host.c_str(), ip.c_str(), srv.c_str());
      std::lock_guard<std::mutex> lk(g_dnsMutex);
      g_dnsCache[host] = ip;
      g_lastGood = srv;
      return true;
    }
  }
  if (err) *err = "dns: no A record for " + host;
  return false;
}

int tcpConnect(const std::string& host, const std::string& port, int timeoutSec,
               std::string* err) {
  std::string ip;
  if (!resolveHost(host, timeoutSec > 5 ? 5 : timeoutSec, ip, err)) return -1;

  int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    if (err) *err = "socket failed";
    return -1;
  }
  // 非阻塞 connect + poll，保证有明确的超时（阻塞 connect 不受 SO_SNDTIMEO 约束）
  int flags = fcntl(fd, F_GETFL, 0);
  fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  struct sockaddr_in sa {};
  sa.sin_family = AF_INET;
  sa.sin_port = htons(static_cast<uint16_t>(atoi(port.c_str())));
  inet_pton(AF_INET, ip.c_str(), &sa.sin_addr);
  int rc = ::connect(fd, reinterpret_cast<struct sockaddr*>(&sa), sizeof sa);
  if (rc != 0 && errno == EINPROGRESS) {
    struct pollfd pfd {};
    pfd.fd = fd;
    pfd.events = POLLOUT;
    if (::poll(&pfd, 1, timeoutSec * 1000) > 0) {
      int soerr = 0;
      socklen_t sl = sizeof soerr;
      getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &sl);
      if (soerr == 0) rc = 0;
    }
  }
  if (rc != 0) {
    if (err) *err = std::string("connect failed to ") + ip;
    ::close(fd);
    return -1;
  }
  fcntl(fd, F_SETFL, flags);
  struct timeval tv {};
  tv.tv_sec = timeoutSec;
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
  return fd;
}

bool g_insecureTls = false;  // 设备 CA 不全时降级，见 requestOnce 的重试

SSL_CTX* sslCtx() {
  static SSL_CTX* ctxSecure = nullptr;
  static SSL_CTX* ctxInsecure = nullptr;
  // 首帧可能被多个抓取线程同时撞上，必须串行化
  static std::mutex mu;
  std::lock_guard<std::mutex> lk(mu);
  SSL_CTX*& slot = g_insecureTls ? ctxInsecure : ctxSecure;
  if (slot) return slot;
  SSL_library_init();
  SSL_load_error_strings();
  OpenSSL_add_all_algorithms();
  SSL_CTX* ctx = SSL_CTX_new(TLS_client_method());
  if (!ctx) return nullptr;
  SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
  if (g_insecureTls) {
    SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, nullptr);
    slot = ctx;
    return ctx;
  }
  bool ok = false;
  if (!g_caFile.empty()) {
    ok = SSL_CTX_load_verify_locations(ctx, g_caFile.c_str(), nullptr) == 1;
    if (!ok) logWarn("http: load CA failed: %s", g_caFile.c_str());
  }
  if (!ok) ok = SSL_CTX_set_default_verify_paths(ctx) == 1;
  if (ok) {
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, nullptr);
  } else {
    // 设备上很可能没有 CA bundle；退化成不校验，否则整个联网功能不可用。
    logWarn("http: no CA bundle, TLS certificate verification disabled");
    SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, nullptr);
  }
  slot = ctx;
  return ctx;
}

bool readAll(int fd, SSL* ssl, std::string& out, size_t maxBytes) {
  char buf[16384];
  for (;;) {
    int n = ssl ? SSL_read(ssl, buf, sizeof buf) : static_cast<int>(::recv(fd, buf, sizeof buf, 0));
    if (n > 0) {
      out.append(buf, static_cast<size_t>(n));
      if (out.size() > maxBytes) return true;
      continue;
    }
    if (ssl) {
      int e = SSL_get_error(ssl, n);
      if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) continue;
      if (e == SSL_ERROR_ZERO_RETURN) return true;
      return !out.empty();
    }
    if (n == 0) return true;
    return !out.empty();
  }
}

bool sendAll(int fd, SSL* ssl, const std::string& data) {
  size_t off = 0;
  while (off < data.size()) {
    int n = ssl ? SSL_write(ssl, data.data() + off, static_cast<int>(data.size() - off))
                : static_cast<int>(::send(fd, data.data() + off, data.size() - off, 0));
    if (n <= 0) return false;
    off += static_cast<size_t>(n);
  }
  return true;
}

std::string lowerAscii(std::string s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return s;
}

// 从 chunked 编码里取出实体
std::string decodeChunked(const std::string& in) {
  std::string out;
  size_t i = 0;
  while (i < in.size()) {
    size_t eol = in.find("\r\n", i);
    if (eol == std::string::npos) break;
    std::string lenLine = in.substr(i, eol - i);
    size_t sc = lenLine.find(';');
    if (sc != std::string::npos) lenLine = lenLine.substr(0, sc);
    long len = strtol(lenLine.c_str(), nullptr, 16);
    i = eol + 2;
    if (len <= 0) break;
    if (i + static_cast<size_t>(len) > in.size()) {
      out.append(in, i, in.size() - i);
      break;
    }
    out.append(in, i, static_cast<size_t>(len));
    i += static_cast<size_t>(len) + 2;
  }
  return out;
}

struct Parsed {
  int status = 0;
  std::string body;
  std::string location;
  std::vector<std::string> cookies;   // 每条 set-cookie 的 name=value 部分
};

bool parseResponse(const std::string& raw, Parsed& p, std::string* err) {
  size_t hdrEnd = raw.find("\r\n\r\n");
  if (hdrEnd == std::string::npos) {
    if (err) *err = "incomplete response header";
    return false;
  }
  std::string head = raw.substr(0, hdrEnd);
  std::string body = raw.substr(hdrEnd + 4);
  int status = 0;
  if (sscanf(head.c_str(), "HTTP/%*d.%*d %d", &status) != 1) {
    if (err) *err = "bad status line";
    return false;
  }
  p.status = status;
  std::string low = lowerAscii(head);
  if (low.find("transfer-encoding: chunked") != std::string::npos && status >= 200 &&
      status != 204 && status != 304) {
    body = decodeChunked(body);
  }
  // 收集所有 set-cookie 的 name=value（忽略属性）
  {
    size_t pos = 0;
    while ((pos = low.find("\r\nset-cookie:", pos)) != std::string::npos) {
      size_t vstart = pos + 13;
      size_t vend = raw.find("\r\n", vstart);
      if (vend == std::string::npos) break;
      std::string line = raw.substr(vstart, vend - vstart);
      size_t semi = line.find(';');
      if (semi != std::string::npos) line = line.substr(0, semi);
      line = trim(line);
      if (!line.empty()) p.cookies.push_back(line);
      pos = vend;
    }
  }
  size_t loc = low.find("\r\nlocation:");
  if (loc != std::string::npos) {
    size_t s = low.find(':', loc) + 1;
    size_t e = low.find("\r\n", s);
    std::string v = head.substr(s, e == std::string::npos ? std::string::npos : e - s);
    while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.erase(v.begin());
    p.location = v;
  }
  p.body.swap(body);
  return true;
}

bool requestOnce(const Url& u, const std::string& hostHeader, const std::string& userAgent,
                 int timeoutSec, Parsed& out, std::string* err, const std::string& method = "GET",
                 const std::string& body = std::string(),
                 const std::string& contentType = std::string(),
                 const std::string& extraHeaders = std::string(), bool retriedInsecure = false) {
  int fd = tcpConnect(u.host, u.port, timeoutSec, err);
  if (fd < 0) {
    logWarn("http: tcp connect %s:%s failed (%s)", u.host.c_str(), u.port.c_str(),
            err ? err->c_str() : "?");
    return false;
  }

  SSL* ssl = nullptr;
  SSL_CTX* ctx = nullptr;
  if (u.https) {
    ctx = sslCtx();
    if (!ctx) {
      ::close(fd);
      if (err) *err = "no ssl context";
      return false;
    }
    ssl = SSL_new(ctx);
    if (!ssl) {
      ::close(fd);
      if (err) *err = "ssl alloc failed";
      return false;
    }
    SSL_set_fd(ssl, fd);
    SSL_set_tlsext_host_name(ssl, u.host.c_str());
    X509_VERIFY_PARAM* param = SSL_get0_param(ssl);
    X509_VERIFY_PARAM_set1_host(param, u.host.c_str(), 0);
    if (SSL_connect(ssl) != 1) {
      unsigned long e = ERR_get_error();
      std::string detail = e ? ERR_error_string(e, nullptr) : "";
      logWarn("http: tls handshake failed for %s (%s)", u.host.c_str(), detail.c_str());
      SSL_free(ssl);
      ::close(fd);
      // 掌机系统的 CA bundle 往往不全，证书校验失败时降级重连一次
      if (!retriedInsecure) {
        g_insecureTls = true;
        logWarn("http: retry %s without certificate verification", u.host.c_str());
        return requestOnce(u, hostHeader, userAgent, timeoutSec, out, err, method, body, contentType,
                           extraHeaders, true);
      }
      if (err) *err = std::string("tls: ") + detail;
      return false;
    }
  }

  std::string req = method + " " + u.path + " HTTP/1.1\r\n";
  req += "Host: " + hostHeader + "\r\n";
  req += "User-Agent: " + userAgent + "\r\n";
  req += "Accept: text/html,application/json,image/avif,image/webp,image/*,*/*\r\n";
  req += "Accept-Language: zh-CN,zh;q=0.9\r\n";
  req += "Accept-Encoding: identity\r\n";
  // Referer 由调用方通过 extraHeaders 传入（不同站点不同），这里不再硬编码。
  if (!extraHeaders.empty()) req += extraHeaders;   // 调用方给的头（Cookie / X-Tt-Token ...）
  if (!body.empty() || method == "POST") {
    req += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    if (!contentType.empty()) req += "Content-Type: " + contentType + "\r\n";
  }
  req += "Connection: close\r\n\r\n";
  if (!body.empty()) req += body;

  bool dbg = u.host.find("lrclib") != std::string::npos;
  if (dbg) logInfo("http[%s]: connected%s, sending %zu bytes", u.host.c_str(), ssl ? " +tls" : "",
                   req.size());
  bool ok = sendAll(fd, ssl, req);
  if (dbg) logInfo("http[%s]: sent ok=%d", u.host.c_str(), (int)ok);
  std::string raw;
  if (ok) ok = readAll(fd, ssl, raw, 32u * 1024 * 1024);
  if (dbg) logInfo("http[%s]: read ok=%d bytes=%zu", u.host.c_str(), (int)ok, raw.size());
  if (ssl) SSL_free(ssl);
  ::close(fd);
  if (!ok && raw.empty()) {
    if (err && err->empty()) *err = "send/recv failed";
    return false;
  }
  return parseResponse(raw, out, err);
}

}  // namespace

void httpSetCaFile(const std::string& path) { g_caFile = path; }

bool builtinFetch(const std::string& url, const std::string& extraHeaders, int timeoutSec,
                  HttpResult& out, std::string* err) {
  std::string cur = url;
  const std::string ua =
      "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) "
      "Chrome/120.0.0.0 Safari/537.36";
  for (int hop = 0; hop < 6; ++hop) {
    Url u;
    if (!parseUrl(cur, u)) {
      if (err) *err = "bad url";
      return false;
    }
    std::string hostHeader = u.host;
    if ((u.https && u.port != "443") || (!u.https && u.port != "80")) hostHeader += ":" + u.port;
    Parsed p;
    std::string e2;
    if (!requestOnce(u, hostHeader, ua, timeoutSec, p, &e2, "GET", std::string(), std::string(),
                     extraHeaders)) {
      if (err) *err = e2;
      return false;
    }
    if ((p.status == 301 || p.status == 302 || p.status == 303 || p.status == 307 ||
         p.status == 308) &&
        !p.location.empty()) {
      if (p.location[0] == '/') {
        cur = std::string(u.https ? "https://" : "http://") + hostHeader + p.location;
      } else {
        cur = p.location;
      }
      continue;
    }
    out.status = p.status;
    out.body.swap(p.body);
    out.cookies = p.cookies;
    return true;
  }
  if (err) *err = "too many redirects";
  return false;
}

// POST application/x-www-form-urlencoded，并自动跟随重定向（番茄登录接口会 307）
static bool postWith(const std::string& url, const std::string& body,
                     const std::string& contentType, const std::string& extraHeaders,
                     int timeoutSec, HttpResult& out, std::string* err) {
  std::string cur = url;
  const std::string ua =
      "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
      "Chrome/120.0.0.0 Safari/537.36";
  for (int hop = 0; hop < 6; ++hop) {
    Url u;
    if (!parseUrl(cur, u)) {
      if (err) *err = "bad url";
      return false;
    }
    std::string hostHeader = u.host;
    if ((u.https && u.port != "443") || (!u.https && u.port != "80")) hostHeader += ":" + u.port;
    Parsed p;
    std::string e2;
    if (!requestOnce(u, hostHeader, ua, timeoutSec, p, &e2, "POST", body, contentType,
                     extraHeaders)) {
      if (err) *err = e2;
      return false;
    }
    if ((p.status == 301 || p.status == 302 || p.status == 303 || p.status == 307 ||
         p.status == 308) &&
        !p.location.empty()) {
      if (p.location[0] == '/') {
        cur = std::string(u.https ? "https://" : "http://") + hostHeader + p.location;
      } else {
        cur = p.location;
      }
      continue;
    }
    out.status = p.status;
    out.body.swap(p.body);
    out.cookies = p.cookies;
    return true;
  }
  if (err) *err = "too many redirects";
  return false;
}

bool builtinPostForm(const std::string& url, const std::string& formBody,
                     const std::string& extraHeaders, int timeoutSec, HttpResult& out,
                     std::string* err) {
  return postWith(url, formBody, "application/x-www-form-urlencoded", extraHeaders, timeoutSec,
                  out, err);
}

bool builtinPostJson(const std::string& url, const std::string& jsonBody,
                     const std::string& extraHeaders, int timeoutSec, HttpResult& out,
                     std::string* err) {
  return postWith(url, jsonBody, "application/json", extraHeaders, timeoutSec, out, err);
}

bool builtinDownload(const std::string& url, const std::string& savePath, int timeoutSec,
                     std::string* err) {
  HttpResult r;
  if (!builtinFetch(url, std::string(), timeoutSec, r, err)) return false;
  if (r.status < 200 || r.status >= 300 || r.body.empty()) {
    if (err) *err = "http " + std::to_string(r.status);
    return false;
  }
  FILE* f = fopen(savePath.c_str(), "wb");
  if (!f) {
    if (err) *err = "open failed";
    return false;
  }
  size_t w = fwrite(r.body.data(), 1, r.body.size(), f);
  fclose(f);
  if (w != r.body.size()) {
    ::remove(savePath.c_str());
    if (err) *err = "short write";
    return false;
  }
  return true;
}

}  // namespace fq
