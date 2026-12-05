// bili_music —— 平台层：机型探测 / 双屏渲染 / 手柄与键盘输入
#pragma once

#include <SDL.h>

#ifndef BANANA
#include "wlview.h"
#else
#include "banana_drm.h"
#endif

#include <string>
#include <vector>

#include "core.h"

namespace duo { struct GlesLayer; }

namespace fq {

// ---------------------------------------------------------------- 屏幕
struct ScreenInfo {
  int windowW = 2048;   // 物理窗口（两块屏拼成一个）
  int windowH = 768;
  int panelW = 1024;    // 单块屏
  int panelH = 768;
  int canvasW = 1024;   // 逻辑画布（竖版 = 上下两屏叠起来）
  int canvasH = 1536;
  bool portrait = true;
  std::string model;
  std::string profileName;
};

// 探测机型：环境变量 → /oem/board.ini → device-tree → 可执行文件名 → 默认
ScreenInfo detectScreen();

// ---------------------------------------------------------------- 按键
enum class Btn {
  Up = 0,
  Down,
  Left,
  Right,
  A,
  B,
  X,
  Y,
  L1,
  L2,
  R1,
  R2,
  Start,
  Select,
  Menu,
  VolUp,
  VolDown,
  Power,
  Quit,
  Count
};
constexpr int kBtnCount = static_cast<int>(Btn::Count);
const char* btnName(Btn b);

struct InputState {
  bool down[kBtnCount] = {};
  bool pressed[kBtnCount] = {};
  bool released[kBtnCount] = {};
  bool repeat[kBtnCount] = {};
  // 摇杆（未使用时为 0）；x/y ∈ [-1,1]
  float axisX = 0;
  float axisY = 0;

  // 触摸（下屏电阻/电容屏）。坐标已换算到画布像素空间：
  // 单屏触摸设备给出 0..panelW / panelH，这里再平移到画布下半（y += panelH）。
  // 没有任何触摸设备时 touchAvailable 为 false，界面不会画触摸提示。
  bool touchAvailable = false;
  bool touchDown = false;      // 手指当前是否在屏上
  bool touchPressed = false;   // 本帧按下
  bool touchReleased = false;  // 本帧抬起（坐标仍是抬起点）
  int touchX = 0;
  int touchY = 0;
  int touchStartX = 0;
  int touchStartY = 0;
  bool touchStartValid = false;

  // 本帧有任何输入动作（用于脏标记重绘）
  bool anyAction() const {
    if (touchPressed || touchReleased || touchDown) return true;
    for (int i = 0; i < kBtnCount; ++i) {
      if (pressed[i] || released[i] || repeat[i]) return true;
    }
    return false;
  }

  void beginFrame() {
    for (int i = 0; i < kBtnCount; ++i) {
      pressed[i] = false;
      released[i] = false;
      repeat[i] = false;
    }
  }
};

// ---------------------------------------------------------------- 平台
class Platform {
 public:
  Platform();
  ~Platform();

  bool init(const std::string& appName, const ScreenInfo& screen);
  // Experimental hybrid compositor: present the bottom panel from cached RGBA
  // layers. Calling this suppresses the software bottom blit for this frame.
  void presentBottomGles(const duo::GlesLayer& chrome, const duo::GlesLayer& cards,
                         int cardsX, int cardsY, int cardsW, int cardsH, int scrollY,
                         const duo::GlesLayer* overlay = nullptr);
  void presentTopGles(const duo::GlesLayer& top);
  // 打印 /dev/input 下所有 event 设备的名称与能力（诊断触摸屏用）
  static void dumpInputs();
  // 监听触摸屏 N 秒，把原始事件打出来（诊断"点下去发了什么"）
  static void dumpTouchEvents(int seconds);
  void shutdown();

  // 事件泵：填好 InputState
  bool pumpEvents(InputState& in);  // 返回 false 表示收到退出事件

  bool frameDropped() const { return frameDropped_; }
  // 渲染：begin() 把 target 切到离屏画布并清屏；end() 贴两屏并 present
  void begin();
  void end();
  void setTopVisible(bool v);
  void setVideoActive(bool on);
  BananaDrm* display();

  SDL_Renderer* renderer() const { return renderer_; }
  SDL_Texture* canvas() const { return canvas_; }
  const ScreenInfo& screen() const { return screen_; }

  // 渲染到离屏画布时用的 viewport 恢复点
  void pushCanvas();
  void popTarget();

  // 无头模式（容器内出图）
  bool headless() const { return headless_; }
  // 保存当前画面（headless 调试用），返回文件路径
  bool saveFrame(const std::string& path);

 private:
  void initEvdev();
  void pollEvdev(InputState& in);
  void pollKeyboard(InputState& in);

  ScreenInfo screen_;
  SDL_Window* window_ = nullptr;
  SDL_Surface* surface_ = nullptr;   // 离屏画布表面（software renderer 的默认 target）
  SDL_Renderer* renderer_ = nullptr;
  SDL_Texture* canvas_ = nullptr;
  bool headless_ = false;
  bool inited_ = false;
  bool frameDropped_ = false;
  bool videoActive_ = false;
  bool glesBottomActive_ = false;
  bool glesTopActive_ = false;
#ifdef BANANA
  BananaDrm drm_;
#endif
  float padX_ = 0.0f;   // 摇杆保持值（evdev 只在变化时发事件）
  float padY_ = 0.0f;
  float padY2_ = 0.0f;  // RZ / Z 备用纵轴
#ifndef BANANA
  bool wlActive_ = false;
  WlView wlTop_;
  WlView wlBot_;
  std::vector<uint8_t> wlPixels_;
#endif

  struct FdSource {
    int fd = -1;
    std::string name;
    std::string path;
    bool isTouch = false;
    int minX = 0, maxX = 0, minY = 0, maxY = 0;
    int rawX = 0, rawY = 0;
    bool hasStick = false;
    int axisX = -1, axisY = -1;
    int axisMinX = 0, axisMaxX = 0, axisMinY = 0, axisMaxY = 0;
    bool touching = false;
    bool haveStart = false;
    int startRawX = 0, startRawY = 0;
    bool seen = false;
    bool logged = false;
  };
  std::vector<FdSource> evdev_;
  // 触摸原始事件回显（前 N 条），用于判断"摸屏到底有没有事件到达"
  int touchRawLogged_ = 0;
  int touchErrLogged_ = 0;
  // 启动后主动重开一次触摸设备：合成器侧 libinput 可能在应用起来后
  // EVIOCREVOKE 掉设备，被 revoke 的 fd 再也读不到事件（read 返回 ENODEV）
  double touchReopenAt_ = 0;
  bool reopenTouch(FdSource& src);
  void checkTouchReopen();
  int lastEmitMs_[kBtnCount] = {};
  bool rawDown_[kBtnCount] = {};
  double downSince_[kBtnCount] = {};
  bool repeatDone_[kBtnCount] = {};
  double nextRepeat_[kBtnCount] = {};
};

}  // namespace fq
