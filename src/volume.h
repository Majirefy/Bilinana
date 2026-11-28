// 系统音量：直接控制 ALSA Master（与 PulseAudio 默认 sink 联动）
#pragma once

#include <string>

namespace duo {

// 读取当前系统音量百分比；失败返回 -1
int systemVolume();
// 设置系统音量（0-100），返回设置后的百分比；失败返回 -1
int setSystemVolume(int volume);

// 应用自己的音量偏好（data/volume.ini）：系统音量被前端重置后仍能恢复
int loadVolumePref(const std::string& path);
void saveVolumePref(const std::string& path, int volume);

}  // namespace duo
