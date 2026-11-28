// 默认清晰度偏好（data/quality.ini）
#pragma once

#include <string>

namespace duo {

int loadQualityPref(const std::string& path);
void saveQualityPref(const std::string& path, int quality);
int loadDanmakuAreaPref(const std::string& path);
int loadLiveQnPref(const std::string& path);
void saveLiveQnPref(const std::string& path, int qn);
int loadStatsPref(const std::string& path);
void saveStatsPref(const std::string& path, bool on);
void saveDanmakuAreaPref(const std::string& path, int area);

}  // namespace duo
