// playurl.h —— B 站 DASH 播放地址（视频 + 音频）
#pragma once

#include <string>
#include <vector>

#include "bili_api.h"

namespace duo {

struct PlayInfo {
  std::string videoUrl;
  std::string audioUrl;
  std::string videoBackup;
  std::string audioBackup;
  std::string codecs;
  int width = 0;
  int height = 0;
  double fps = 0;
  int qn = 0;          // 实际返回的清晰度 id
  long long bandwidth = 0;  // 选中流的码率（bps）
  bool autoDowngraded = false;      // 自动档因 4K 高码率降档
  long long auto4kBandwidth = 0;    // 降档前 4K 流的码率（bps）
  std::vector<int> qns; // 视频源实际提供、且有 AVC/HEVC 硬解的清晰度档
  int audioId = 0;
  double duration = 0;
  bool dash = false;
  bool hwdec = true;   // 按分辨率/帧率决定是否走 rkmpp-copy
};

// qn: 116=1080P60, 80=1080P, 74=720P60, 32=480P
bool fetchPlayInfo(const bili::Auth& auth, const std::string& bvid, long long cid, int qn,
                   PlayInfo& out, std::string* err, bool autoBitrate = false);

// 番剧/影视：ep_id 取流，返回同样的 DASH 信息
bool fetchPgcPlayInfo(const bili::Auth& auth, long long epId, int qn, PlayInfo& out,
                      std::string* err, bool autoBitrate = false);

}  // namespace duo
