# P2 视频可行性测试（2026-12-04）

目标：在 BananaOS 0.6.0 / RG DS Plus 上，用 **软件解码 + 进程内 libmpv** 让 Bili 真正播放视频，
不再走 `headlessVideo()` 的演示模式。

## 结论（截至本次）

| 方案 | 结果 |
|---|---|
| 预编译 mpv（rkmpp/Wayland） | 不可用：缺 libwayland/libxkbcommon/libpulse/libass，且 BananaOS 无 MPP/媒体内核 |
| 预编译 **libmpv**（Bili 自带 `mpv/lib`）+ 桩库 | **可用**：`vo=null` 解码 10 s 720p 用 2.02 s（约 5× 实时） |
| libmpv **SW render API**（1024×768，CPU） | 10.2 fps，太慢 |
| libmpv **OpenGL ES render API**（Panfrost，离屏） | 35.3 fps（performance governor） |
| **GL → GBM → DRM 上屏**（page flip） | **26.6 fps**，首帧 0.45 s（720p 10 s 样本） |

CPU 频率影响巨大：`schedutil` 下 14.2 fps，`banana-perf performance` 下 35.3 fps；Ports 的
`perf = performance` 正好会拉满。

## 已验证的技术路径

1. **libmpv 用 Bili 包里的 `mpv/lib`**，不需要自己编 FFmpeg/mpv。
2. 缺的库用**桩**补：
   - `libass.so.9`、`libpulse.so.0`、`libxkbcommon.so.0`、`libwayland-cursor.so.0`、`libwayland-egl.so.1`：空桩；
   - `libwayland-client.so.0` 必须是**真的**（libmpv 初始化会调用 `wl_list_init`，并引用
     `wl_*_interface` 数据符号），从 Ubuntu arm64 包取 `libwayland-client.so.0.22.0` 即可。
   - 运行时 `LD_LIBRARY_PATH=<bili>/mpv/lib:<stubs>`。
3. 视频用 **OpenGL ES render API** 渲染到 EGL/GBM surface，再 `gbm_surface_lock_front_buffer`
   → `drmModeAddFB` → `drmModePageFlip` 到 DSI-2（上屏）。
4. 下屏 UI 需要走独立的 dumb buffer + page flip；不能再用 SDL 的 Banana dummy 窗口（它占着 DRM
   master，会和 GL/DRM 抢）。

## 为什么不能直接保留 P1 的 SDL dummy

P1 的 `SDL_BANANA_PANELS=stack` 在 `SDL_Init` 时就 `drmSetMaster` 并接管两块屏。视频需要
EGL/GBM 在同一个 DRM 设备上 page flip 上屏，**同一时刻只能有一个 DRM master**。因此 P2 必须把
显示层换成自己的双屏 backend：

- 上屏：EGL/GBM + libmpv GL render + page flip；
- 下屏：软件画布（Bili 原有）→ dumb buffer + page flip；
- 输入：继续 Bili 的 evdev，不变。

## 剩余集成工作

1. `src/banana_drm.{h,cpp}`：DRM master、两块 DSI 的 CRTC/mode、dumb buffer、EGL/GBM、page flip。
2. `Platform`：去掉 SDL dummy 窗口，`end()` 把画布下半贴下屏；上半在播放时交给视频。
3. `VideoPlayer`：把子进程 mpv + JSON IPC 换成 libmpv（属性/事件 + render context）。
4. `app.cpp`：`headlessVideo()` 只在 `BILIRGDS_NO_PANELS`/`--shot` 时返回 true；播放时
   `plat.setVideoActive(true)`，停止时恢复上屏 UI。
5. 音频：libmpv `ao=alsa`，确认 rk817/aw88166 路由。
6. 字幕/弹幕：当前桩掉了 libass，第一版先关闭弹幕渲染；后续补真 libass 或自绘 ASS。
7. 认证/网络：libmpv 的 FFmpeg TLS 需要 `tls-ca-file` 或 `SSL_CERT_FILE`；B 站 URL 需要
   `referrer`/`user-agent`。

## 设备上的验证入口

- `/data/roms/ports/MpvGLDRM.sh`：用 10 s Big Buck Bunny 样本，走 libmpv GL → DSI-2；
  运行 20 s 自动退出。可以看到上屏视频、下屏保持菜单最后一帧（P2 集成前）。
- 日志：`/data/bili-test/gldrm.log`。

## 预期性能

- 720p30：可达（26.6 fps 实测，含 page flip 等待）。
- 720p60 / 1080p30：需要优化（减少 page flip 等待、720p 原生渲染、可能只跑 30 fps UI）。
- 1080p60 / 4K / HEVC：现有内核无硬解，不现实；需要自定义内核。
