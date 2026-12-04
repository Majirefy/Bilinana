#include "volume.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>

namespace duo {

namespace {
int parsePercent(const char* line) {
  const char* p = std::strchr(line, '[');
  while (p) {
    int v = 0;
    if (std::sscanf(p + 1, "%d%%", &v) == 1) return std::clamp(v, 0, 100);
    p = std::strchr(p + 1, '[');
  }
  return -1;
}
}  // namespace

int systemVolume() {
  // BananaOS: /usr/libexec/banana/volume knows the card that plays (rk817 or aw88166)
  // and the right control/curve. It is what bananad's volume keys use.
  FILE* fp = popen("/usr/libexec/banana/volume get 2>/dev/null", "r");
  if (fp) {
    int v = -1;
    if (std::fscanf(fp, "%d", &v) == 1 && v >= 0 && v <= 100) { pclose(fp); return v; }
    pclose(fp);
  }
  fp = popen("/usr/bin/amixer -M sget Master 2>/dev/null", "r");
  if (!fp) return -1;
  char line[256];
  int pct = -1;
  while (std::fgets(line, sizeof(line), fp)) {
    if (std::strstr(line, "Front Left:") == nullptr && std::strstr(line, "Mono:") == nullptr)
      continue;
    pct = parsePercent(line);
    if (pct >= 0) break;
  }
  pclose(fp);
  return pct;
}

int setSystemVolume(int volume) {
  volume = std::clamp(volume, 0, 100);
  char cmd[160];
  std::snprintf(cmd, sizeof(cmd), "/usr/libexec/banana/volume set %d >/dev/null 2>&1", volume);
  if (std::system(cmd) != 0) {
    std::snprintf(cmd, sizeof(cmd), "/usr/bin/amixer -M sset Master %d%% unmute >/dev/null 2>&1", volume);
    if (std::system(cmd) != 0) return -1;
  }
  return systemVolume();
}

int loadVolumePref(const std::string& path) {
  std::ifstream f(path);
  if (!f) return -1;
  std::string line;
  while (std::getline(f, line)) {
    if (line.rfind("volume=", 0) != 0) continue;
    int v = std::atoi(line.c_str() + 7);
    if (v >= 0 && v <= 100) return v;
  }
  return -1;
}

void saveVolumePref(const std::string& path, int volume) {
  std::ofstream f(path, std::ios::trunc);
  if (!f) return;
  f << "volume=" << std::clamp(volume, 0, 100) << "\n";
}

}  // namespace duo
