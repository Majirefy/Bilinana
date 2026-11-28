#include "live.h"

#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <zlib.h>

#include <openssl/ssl.h>
#include <openssl/err.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <random>

#include "core.h"
#include "http.h"

namespace duo {
namespace {
const char* kLiveHost = "https://api.live.bilibili.com";

std::string b64(const unsigned char* p, int n) {
  static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string s;
  int i = 0;
  while (i + 2 < n) {
    unsigned v = (p[i] << 16) | (p[i + 1] << 8) | p[i + 2];
    s += t[(v >> 18) & 63]; s += t[(v >> 12) & 63]; s += t[(v >> 6) & 63]; s += t[v & 63];
    i += 3;
  }
  if (i < n) {
    unsigned v = p[i] << 16;
    if (i + 1 < n) v |= p[i + 1] << 8;
    s += t[(v >> 18) & 63]; s += t[(v >> 12) & 63];
    s += (i + 1 < n) ? t[(v >> 6) & 63] : '=';
    s += '=';
  }
  return s;
}

std::string httpsUrl(const std::string& u) {
  if (u.rfind("//", 0) == 0) return "https:" + u;
  if (u.rfind("http://", 0) == 0) return "https://" + u.substr(7);
  return u;
}

bool httpJsonCookie(const std::string& cookie, const std::string& url, fq::Json& out, std::string& err);

bool httpJsonLive(const bili::Auth& a, const std::string& url, fq::Json& out, std::string& err) {
  return httpJsonCookie(a.cookieHeader(), url, out, err);
}

bool httpJsonCookie(const std::string& cookie, const std::string& url, fq::Json& out, std::string& err) {
  std::string h = "Referer: https://live.bilibili.com/\r\nOrigin: https://live.bilibili.com\r\n";
  h += "Accept: application/json, text/plain, */*\r\n";
  if (!cookie.empty()) h += "Cookie: " + cookie + "\r\n";
  fq::HttpResult r;
  std::string e;
  if (!fq::builtinFetch(url, h, 20, r, &e) || !fq::jsonParse(r.body, out)) {
    err = e.empty() ? "网络请求失败" : e;
    return false;
  }
  if (out.numOf("code", -1) != 0) {
    err = out.strOf("message");
    if (err.empty()) err = out.strOf("msg");
    if (err.empty()) err = "接口错误";
    return false;
  }
  return true;
}

int connectHost(const std::string& host, int port) {
  struct addrinfo hints{};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  struct addrinfo* res = nullptr;
  std::string ps = std::to_string(port);
  if (getaddrinfo(host.c_str(), ps.c_str(), &hints, &res) != 0) return -1;
  int fd = -1;
  for (auto* p = res; p; p = p->ai_next) {
    fd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
    if (fd < 0) continue;
    if (connect(fd, p->ai_addr, p->ai_addrlen) == 0) break;
    close(fd);
    fd = -1;
  }
  freeaddrinfo(res);
  return fd;
}

std::string be32(const std::string& s, size_t off) {
  if (off + 4 > s.size()) return "";
  uint32_t v = ((unsigned char)s[off] << 24) | ((unsigned char)s[off + 1] << 16) |
               ((unsigned char)s[off + 2] << 8) | (unsigned char)s[off + 3];
  char b[5]; memcpy(b, &v, 4); b[4] = 0; return std::string(b, 4);
}

uint32_t rd32(const char* p) {
  return ((unsigned char)p[0] << 24) | ((unsigned char)p[1] << 16) |
         ((unsigned char)p[2] << 8) | (unsigned char)p[3];
}
uint16_t rd16(const char* p) {
  return ((unsigned char)p[0] << 8) | (unsigned char)p[1];
}
void wr32(std::string& s, uint32_t v) {
  s.push_back((char)(v >> 24)); s.push_back((char)(v >> 16)); s.push_back((char)(v >> 8)); s.push_back((char)v);
}
void wr16(std::string& s, uint16_t v) { s.push_back((char)(v >> 8)); s.push_back((char)v); }

bool unzip(const std::string& in, std::string& out) {
  z_stream zs{};
  if (inflateInit(&zs) != Z_OK) return false;
  zs.next_in = (Bytef*)in.data(); zs.avail_in = (uInt)in.size();
  char buf[65536];
  zs.next_out = (Bytef*)buf; zs.avail_out = sizeof(buf);
  int rc = Z_OK;
  while ((rc = inflate(&zs, Z_NO_FLUSH)) == Z_OK || rc == Z_STREAM_END) {
    size_t n = sizeof(buf) - zs.avail_out;
    if (n) out.append(buf, n);
    if (rc == Z_STREAM_END) break;
    zs.next_out = (Bytef*)buf; zs.avail_out = sizeof(buf);
  }
  inflateEnd(&zs);
  return !out.empty();
}
}  // namespace

bool fetchLiveStream(const bili::Auth& auth, long long roomId, const std::string& uname,
                     LiveStream& out, std::string& err, int qn) {
  out = LiveStream{};
  out.roomId = roomId;
  out.uname = uname;
  fq::Json info;
  if (!httpJsonLive(auth, std::string(kLiveHost) + "/room/v1/Room/get_info?room_id=" + std::to_string(roomId), info, err))
    return false;
  const fq::Json* d = info.get("data");
  if (!d) { err = "直播间信息为空"; return false; }
  out.live = (int)d->numOf("live_status", 0) == 1;
  out.portrait = d->boolOf("is_portrait", false);
  out.online = (int)d->numOf("online", 0);
  out.title = d->strOf("title");
  out.cover = httpsUrl(d->strOf("user_cover"));
  if (out.cover.empty()) out.cover = httpsUrl(d->strOf("keyframe"));
  if (out.title.empty()) out.title = "直播";
  if (!out.live) { err = "主播暂未开播"; return false; }
  out.description = d->strOf("description");
  {
    std::string pa = d->strOf("parent_area_name");
    std::string an = d->strOf("area_name");
    out.area = pa;
    if (!an.empty()) out.area += (out.area.empty() ? "" : " · ") + an;
  }

  // 主播头像与房间简介在 getInfoByRoom 里更完整
  {
    fq::Json inf;
    std::string e2;
    if (httpJsonLive(auth, std::string(kLiveHost) + "/xlive/web-room/v1/index/getInfoByRoom?room_id=" +
                                   std::to_string(roomId), inf, e2)) {
      const fq::Json* dd = inf.get("data");
      const fq::Json* ri = dd ? dd->get("room_info") : nullptr;
      const fq::Json* ai = dd ? dd->get("anchor_info") : nullptr;
      const fq::Json* bi = ai ? ai->get("base_info") : nullptr;
      if (ri) {
        if (out.description.empty()) out.description = ri->strOf("description");
      }
      if (bi) {
        std::string face = bi->strOf("face");
        if (!face.empty()) out.face = httpsUrl(face);
        std::string un = bi->strOf("uname");
        if (!un.empty()) out.uname = un;
      }
    }
  }

  fq::Json play;
  std::string url = std::string(kLiveHost) + "/xlive/web-room/v2/index/getRoomPlayInfo?room_id=" +
                    std::to_string(roomId) +
                    "&protocol=0,1&format=0,1,2&codec=0,1&qn=" + std::to_string(qn) +
                    "&platform=web&ptype=8&dolby=5&panorama=1";
  if (!httpJsonLive(auth, url, play, err)) return false;
  const fq::Json* pd = play.get("data");
  const fq::Json* pi = pd ? pd->get("playurl_info") : nullptr;
  const fq::Json* pu = pi ? pi->get("playurl") : nullptr;
  const fq::Json* streams = pu ? pu->get("stream") : nullptr;
  if (!streams || !streams->isArr()) { err = "没有可用的直播流"; return false; }

  struct Cand { std::string url; int rank = 0; };
  std::vector<Cand> cands;
  for (const fq::Json& s : streams->arr) {
    std::string proto = s.strOf("protocol_name");
    const fq::Json* fmts = s.get("format");
    if (!fmts || !fmts->isArr()) continue;
    for (const fq::Json& f : fmts->arr) {
      std::string fmt = f.strOf("format_name");
      // 直播优先 FLV+AVC：掌机上 1s 左右出画；HLS 要等分片/初始化段，实测 6–9s。
      // FLV+HEVC 在 mpv 0.41 会卡住，直接跳过。
      int pr = 0;
      if (proto == "http_stream" && fmt == "flv") pr = 100;
      else if (proto == "http_hls") pr = (fmt == "fmp4" ? 40 : 35);
      else pr = 10;
      const fq::Json* codecs = f.get("codec");
      if (!codecs || !codecs->isArr()) continue;
      for (const fq::Json& c : codecs->arr) {
        std::string cn = c.strOf("codec_name");
        if (proto == "http_stream" && fmt == "flv" && cn == "hevc") continue;
        int cr = cn == "hevc" ? 8 : cn == "avc" ? 6 : 1;
        const fq::Json* ui = c.get("url_info");
        if (!ui || !ui->isArr()) continue;
        std::string base = c.strOf("base_url");
        for (const fq::Json& u : ui->arr) {
          std::string host = u.strOf("host");
          std::string extra = u.strOf("extra");
          if (host.empty() || base.empty()) continue;
          std::string full = httpsUrl(host + base + extra);
          cands.push_back({full, pr + cr});
          break;
        }
      }
    }
  }
  if (cands.empty()) { err = "没有可播放的直播地址"; return false; }
  std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.rank > b.rank; });
  out.url = cands.front().url;
  {
    size_t p = out.url.find("origin_bitrate=");
    if (p != std::string::npos) {
      long long kbps = atoll(out.url.c_str() + p + 15);
      if (kbps > 0) out.bitrate = kbps * 1000;
    }
  }
  // 竖屏给 mpv 旋转，走 gpu/copy 更稳；横屏走 dmabuf 零拷贝。
  out.hwdec = !out.portrait;
  fq::logInfo("live room=%lld portrait=%d %s online=%d url=%.90s", roomId, (int)out.portrait,
              out.title.c_str(), out.online, out.url.c_str());
  return true;
}

LiveChat::~LiveChat() { stop(); }

bool LiveChat::start(long long roomId, const bili::Auth& auth, std::string* err) {
  stop();
  stop_ = false;
  running_ = true;
  status = "连接弹幕中…";
  std::string cookie = auth.cookieHeader();
  th_ = std::thread([this, roomId, cookie]() {
    std::string token, host = "broadcastlv.chat.bilibili.com";
    // 取 token；B 站偶尔风控 -352，失败时仍尝试无 token 连接。
    {
      fq::Json j;
      std::string e;
      if (httpJsonCookie(cookie, std::string(kLiveHost) +
                       "/room/v1/Danmu/getConf?room_id=" + std::to_string(roomId) +
                       "&platform=pc&player=web", j, e)) {
        const fq::Json* d = j.get("data");
        if (d) {
          token = d->strOf("token");
          // 掌机到 443 的 Upgrade 会被黑洞，2244 明文可用；固定 broadcastlv 最稳。
          // token 与 host 无关，不再采用可能无法解析的 host_list。
        }
      }
    }
    run(roomId, cookie, token, host);
  });
  (void)err;
  return true;
}

void LiveChat::stop() {
  stop_ = true;
  if (fd_ >= 0) { ::shutdown(fd_, SHUT_RDWR); }
  if (th_.joinable()) th_.join();
  if (ssl_) { SSL_free((SSL*)ssl_); ssl_ = nullptr; }
  if (ctx_) { SSL_CTX_free((SSL_CTX*)ctx_); ctx_ = nullptr; }
  if (fd_ >= 0) { close(fd_); fd_ = -1; }
  running_ = false;
}

void LiveChat::drain(std::vector<LiveMsg>& out) {
  std::lock_guard<std::mutex> lk(mu_);
  out.insert(out.end(), msgs_.begin(), msgs_.end());
  msgs_.clear();
}

void LiveChat::addMsg(const std::string& user, const std::string& text) {
  if (text.empty()) return;
  std::lock_guard<std::mutex> lk(mu_);
  msgs_.push_back({user.empty() ? "观众" : user, text, 0});
  if (msgs_.size() > 200) msgs_.erase(msgs_.begin(), msgs_.begin() + (msgs_.size() - 200));
}

void LiveChat::run(long long roomId, std::string cookie, std::string token, std::string host) {
  // B 站弹幕在 2244 提供明文 WebSocket；掌机到 443 的 Upgrade 会被网络黑洞，
  // 但 2244 实测可直接 101，因此这里不再走 TLS。
  fd_ = connectHost(host, 2244);
  if (fd_ < 0) { status = "弹幕连接失败（DNS/网络）"; running_ = false; return; }
  timeval tv{30, 0};
  setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  SSL_CTX_free((SSL_CTX*)ctx_);
  ctx_ = nullptr;
  SSL_free((SSL*)ssl_);
  ssl_ = nullptr;
  fq::logInfo("live chat connect host=%s port=2244 tokenLen=%d", host.c_str(), (int)token.size());

  unsigned char rnd[16];
  std::random_device rd;
  for (auto& b : rnd) b = (unsigned char)rd();
  std::string key = b64(rnd, 16);
  std::string req = "GET /sub HTTP/1.1\r\nHost: " + host +
                    "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: " + key +
                    "\r\nSec-WebSocket-Version: 13\r\nOrigin: https://live.bilibili.com\r\n"
                    "User-Agent: Mozilla/5.0\r\nCookie: " + cookie + "\r\n\r\n";
  if (!writeAll(req)) { status = "弹幕握手发送失败"; running_ = false; return; }
  std::string hdr;
  char buf[4096];
  while (hdr.find("\r\n\r\n") == std::string::npos) {
    int n = readSome(buf, sizeof(buf));
    if (n <= 0) { status = "弹幕握手无响应"; running_ = false; return; }
    hdr.append(buf, n);
    if (hdr.size() > 8192) break;
  }
  if (hdr.find(" 101 ") == std::string::npos) { status = "弹幕握手被拒绝"; running_ = false; return; }

  long long uid = 0;
  size_t up = cookie.find("DedeUserID=");
  if (up != std::string::npos) uid = atoll(cookie.c_str() + up + 11);
  std::string body = "{\"uid\":" + std::to_string(uid) + ",\"roomid\":" + std::to_string(roomId) +
                     ",\"protover\":2,\"platform\":\"web\",\"type\":2,\"key\":\"" + token + "\"}";
  std::string pkt;
  wr32(pkt, (uint32_t)(16 + body.size())); wr16(pkt, 16); wr16(pkt, 2); wr32(pkt, 7); wr32(pkt, 1);
  pkt += body;
  fq::logInfo("live auth bodyLen=%d", (int)body.size());
  if (!sendFrame(pkt, 0x2)) { status = "弹幕认证发送失败"; running_ = false; return; }
  status = "弹幕已连接";
  fq::logInfo("live chat authed room=%lld", roomId);

  double lastBeat = 0;
  while (!stop_) {
    std::string payload;
    int op = 0;
    if (!readFrame(payload, op)) {
      if (stop_) break;
      status = "弹幕连接已断开";
      fq::logInfo("live chat recv closed");
      break;
    }
    if (op == 0x8) { status = "弹幕被服务器关闭"; fq::logInfo("live chat server close frame"); break; }
    if (op == 0x9) { sendFrame(payload, 0xA); continue; }
    if (op == 0x1 || op == 0x2) handlePacket(payload, 0);
    double now = fq::nowSeconds();
    if (now - lastBeat > 25) {
      std::string hb;
      wr32(hb, 16); wr16(hb, 16); wr16(hb, 2); wr32(hb, 2); wr32(hb, 1);
      sendFrame(hb, 0x2);
      lastBeat = now;
    }
  }
  running_ = false;
}

bool LiveChat::writeAll(const std::string& data) {
  int off = 0;
  while (off < (int)data.size()) {
    int r = (int)::send(fd_, data.data() + off, data.size() - off, MSG_NOSIGNAL);
    if (r <= 0) {
      if (errno == EINTR) continue;
      return false;
    }
    off += r;
  }
  return true;
}

int LiveChat::readSome(char* buf, int n) {
  for (;;) {
    int r = (int)::recv(fd_, buf, n, 0);
    if (r > 0) return r;
    if (r == 0) return 0;
    if (errno == EINTR) continue;
    return -1;
  }
}

bool LiveChat::sendFrame(const std::string& payload, int opcode) {
  if (fd_ < 0) return false;
  std::string f;
  f.push_back((char)(0x80 | (opcode & 0xF)));
  size_t n = payload.size();
  if (n < 126) f.push_back((char)(0x80 | n));
  else if (n <= 0xFFFF) { f.push_back((char)(0x80 | 126)); f.push_back((char)(n >> 8)); f.push_back((char)n); }
  else { f.push_back((char)(0x80 | 127)); for (int i = 7; i >= 0; --i) f.push_back((char)((uint64_t)n >> (i * 8))); }
  unsigned char mask[4];
  std::random_device rd;
  for (auto& b : mask) b = (unsigned char)rd();
  f.append((char*)mask, 4);
  for (size_t i = 0; i < n; ++i) f.push_back((char)((unsigned char)payload[i] ^ mask[i % 4]));
  return writeAll(f);
}

bool LiveChat::readFrame(std::string& payload, int& opcode) {
  auto rd = [&](char* p, int n) -> bool {
    int got = 0;
    while (got < n) {
      int r = readSome(p + got, n - got);
      if (r <= 0) return false;
      got += r;
    }
    return true;
  };
  char h[2];
  if (!rd(h, 2)) return false;
  opcode = h[0] & 0xF;
  bool masked = (h[1] & 0x80) != 0;
  uint64_t len = h[1] & 0x7F;
  if (len == 126) { char b[2]; if (!rd(b, 2)) return false; len = rd16(b); }
  else if (len == 127) { char b[8]; if (!rd(b, 8)) return false; len = 0; for (int i = 0; i < 8; ++i) len = (len << 8) | (unsigned char)b[i]; }
  char mask[4] = {0, 0, 0, 0};
  if (masked && !rd(mask, 4)) return false;
  if (len > 8 * 1024 * 1024) return false;
  payload.resize((size_t)len);
  if (len && !rd(&payload[0], (int)len)) return false;
  if (masked) for (size_t i = 0; i < payload.size(); ++i) payload[i] ^= mask[i % 4];
  return true;
}

void LiveChat::handlePacket(const std::string& body, int protover) {
  size_t off = 0;
  while (off + 16 <= body.size()) {
    uint32_t plen = rd32(body.data() + off);
    uint16_t hlen = rd16(body.data() + off + 4);
    uint16_t pv = rd16(body.data() + off + 6);
    uint32_t op = rd32(body.data() + off + 8);
    if (plen < hlen || off + plen > body.size()) break;
    std::string data = body.substr(off + hlen, plen - hlen);
    if (pv == 2 && !data.empty()) {
      std::string un;
      if (unzip(data, un)) handlePacket(un, 0);
    } else if (op == 5) {
      fq::Json j;
      if (fq::jsonParse(data, j)) {
        std::string cmd = j.strOf("cmd");
        if (cmd.rfind("DANMU_MSG", 0) == 0) {
          const fq::Json* info = j.get("info");
          if (info && info->isArr() && info->arr.size() > 2) {
            std::string text = info->arr[1].strRaw();
            std::string user;
            const fq::Json& u = info->arr[2];
            if (u.isArr() && u.arr.size() > 1) user = u.arr[1].strRaw();
            addMsg(user, text);
          }
        }
      }
    } else if (op == 8) {
      fq::Json j;
      if (fq::jsonParse(data, j) && j.numOf("code", 0) != 0)
        status = "弹幕认证失败";
    }
    off += plen;
  }
}

}  // namespace duo
