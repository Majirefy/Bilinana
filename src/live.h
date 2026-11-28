// live.h —— B 站直播：房间信息/取流 + 弹幕 WebSocket
#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "bili_api.h"

namespace duo {

struct LiveStream {
  long long roomId = 0;
  std::string title;
  std::string uname;
  std::string face;
  std::string description;
  std::string area;
  std::string cover;
  std::string url;       // HLS/FLV
  bool portrait = false;
  bool live = false;
  int online = 0;
  long long bitrate = 0;   // 源声明码率 bps（FLV URL 的 origin_bitrate）
  bool hwdec = true;     // 横屏走 dmabuf 零拷贝
  std::string err;
};

struct LiveMsg {
  std::string user;
  std::string text;
  double at = 0;
};

// 拉房间信息 + 播放地址（HLS fmp4/ts 优先，FLV 兜底，HEVC 优先）
bool fetchLiveStream(const bili::Auth& auth, long long roomId, const std::string& uname,
                     LiveStream& out, std::string& err, int qn = 10000);

// 直播弹幕：后台线程收 WebSocket，app 每帧 drain 一次
class LiveChat {
 public:
  ~LiveChat();
  bool start(long long roomId, const bili::Auth& auth, std::string* err);
  void stop();
  bool active() const { return running_; }
  void drain(std::vector<LiveMsg>& out);
  std::string status;  // 连接状态/错误，给 UI 用

 private:
  void run(long long roomId, std::string cookie, std::string token, std::string host);
  bool writeAll(const std::string& data);
  int readSome(char* buf, int n);
  bool sendFrame(const std::string& payload, int opcode);
  bool readFrame(std::string& payload, int& opcode);
  void handlePacket(const std::string& body, int protover);
  void addMsg(const std::string& user, const std::string& text);

  std::thread th_;
  std::atomic<bool> running_{false};
  std::atomic<bool> stop_{false};
  int fd_ = -1;
  void* ssl_ = nullptr;
  void* ctx_ = nullptr;
  std::mutex mu_;
  std::vector<LiveMsg> msgs_;
};

}  // namespace duo
