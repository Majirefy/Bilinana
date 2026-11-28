#include "quality.h"

#include <cstdlib>
#include <fstream>

namespace duo {

int loadQualityPref(const std::string& path) {
  std::ifstream f(path);
  if (!f) return -1;
  std::string line;
  while (std::getline(f, line)) {
    if (line.rfind("quality=", 0) != 0) continue;
    int v = std::atoi(line.c_str() + 8);
    if (v >= 0 && v <= 5) return v;
  }
  return -1;
}

void saveQualityPref(const std::string& path, int quality) {
  if (quality < 0 || quality > 5) return;
  std::ofstream f(path, std::ios::trunc);
  if (!f) return;
  f << "quality=" << quality << "\n";
}

int loadDanmakuAreaPref(const std::string& path) {
  std::ifstream f(path);
  if (!f) return -1;
  std::string line;
  while (std::getline(f, line)) {
    if (line.rfind("danmaku_area=", 0) != 0) continue;
    int v = std::atoi(line.c_str() + 13);
    if (v == 10 || v == 25 || v == 50 || v == 75 || v == 100) return v;
  }
  return -1;
}

void saveDanmakuAreaPref(const std::string& path, int area) {
  if (area != 10 && area != 25 && area != 50 && area != 75 && area != 100) return;
  std::ofstream f(path, std::ios::trunc);
  if (!f) return;
  f << "danmaku_area=" << area << "\n";
}

int loadLiveQnPref(const std::string& path) {
  FILE* f = fopen(path.c_str(), "r");
  if (!f) return -1;
  int qn = -1;
  char k[32]; int v;
  while (fscanf(f, "%31[^=]=%d\n", k, &v) == 2) {
    if (std::string(k) == "qn") qn = v;
  }
  fclose(f);
  return qn;
}

void saveLiveQnPref(const std::string& path, int qn) {
  FILE* f = fopen(path.c_str(), "w");
  if (!f) return;
  fprintf(f, "qn=%d\n", qn);
  fclose(f);
}

int loadStatsPref(const std::string& path) {
  FILE* f = fopen(path.c_str(), "r");
  if (!f) return -1;
  int on = -1;
  char k[32]; int v;
  while (fscanf(f, "%31[^=]=%d\n", k, &v) == 2) {
    if (std::string(k) == "on") on = v;
  }
  fclose(f);
  return on;
}

void saveStatsPref(const std::string& path, bool on) {
  FILE* f = fopen(path.c_str(), "w");
  if (!f) return;
  fprintf(f, "on=%d\n", on ? 1 : 0);
  fclose(f);
}

}  // namespace duo
