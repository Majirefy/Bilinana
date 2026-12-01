// Wayland 显示层：只用 wl_shm 直接贴像素，不依赖 EGL/GLES。
//
// 为什么要自己写：SDL 2.30 的 wayland 后端没有实现 CreateWindowFramebuffer，
// 它的 software renderer 会退到“创建 GL 纹理渲染到窗口”这条路，而这条路要求
// EGL + wayland-egl；设备上要是不满足，SDL 会在 SDL_RecreateWindow 里崩掉。
// 所以这里让 SDL 用 offscreen 驱动离屏渲染，自己把像素通过 shm 贴到合成器。
#ifndef FQ_WLVIEW_H
#define FQ_WLVIEW_H

#include <cstdint>
#include <string>
#include <vector>

struct wl_display;
struct wl_registry;
struct wl_compositor;
struct wl_shm;
struct wl_output;
struct wl_surface;
struct wl_buffer;
struct xdg_wm_base;
struct xdg_surface;
struct xdg_toplevel;

namespace fq {

class WlView {
 public:
  WlView() = default;
  ~WlView();

  // 连接合成器并建立全屏窗口；失败时 err_ 里有原因。
  bool init(int w, int h, const char* title, int outputIndex = -1);
  int outputCount() const { return (int)outputs_.size(); }
  bool ok() const { return ok_; }
  const std::string& error() const { return err_; }

  // 把 ARGB8888（小端即 BGRA 字节序）像素贴到屏幕。
  bool present(const void* argb, int w, int h);
  // 上屏被 mpv 全屏窗口遮住时隐藏这层，避免残留的预览帧盖住视频。
  void setVisible(bool v);
  int width() const { return bufW_; }
  int height() const { return bufH_; }

  // 非阻塞处理挂起事件；窗口被关时返回 false。
  bool pump(int timeoutMs = 0);

  void shutdown();

  // registry 回调需要访问，故公开（只在 wlview.cpp 内部使用）
  void bindGlobal(wl_registry* reg, uint32_t name, const char* iface, uint32_t version);
  void noteConfigureSize(int w, int h) {
    pendingW_ = w;
    pendingH_ = h;
  }

 private:
  bool connectDisplay();
  bool createBuffers(int w, int h);
  void applyPendingSize();
  wl_buffer* acquireBuffer();
  bool visible_ = true;
  int outIndex_ = -1;

  wl_display* display_ = nullptr;
  wl_registry* registry_ = nullptr;
  wl_compositor* compositor_ = nullptr;
  wl_shm* shm_ = nullptr;
  xdg_wm_base* wmBase_ = nullptr;
  wl_surface* surface_ = nullptr;
  xdg_surface* xdgSurface_ = nullptr;
  xdg_toplevel* toplevel_ = nullptr;

  std::vector<wl_output*> outputs_;
  std::vector<wl_buffer*> buffers_;
  std::vector<void*> bufferData_;
  // 全透明"占位"缓冲：隐藏上屏时贴它，而不是 attach(NULL)。
  // attach(NULL) 会让 Weston 14 把这一层当作无缓冲的遮挡物，底下 mpv 的
  // dmabuf 视频层不再被合成，屏幕就只剩背景黑。
  wl_buffer* hideBuf_ = nullptr;
  void* hideData_ = nullptr;
  uint8_t busy_[2] = {0, 0};  // 0=空闲 1=合成器持有
  int bufW_ = 0, bufH_ = 0;
  int pendingW_ = 0, pendingH_ = 0;

  bool ok_ = false;
  bool closed_ = false;
  std::string err_;
};

// 供 platform 层判断：当前环境看起来有 wayland 合成器
bool wlEnvAvailable();

}  // namespace fq

#endif  // FQ_WLVIEW_H
