# AGENTS.md — 给下一个接手 Bilinana 的 Agent

> 这不是用户文档，而是一份**工程踩坑记录**：Bilinana 从 1.0.0 到 1.1.4 的开发、实机适配和
> GPU 合成器改造中，真正花过时间的问题、错误日志和修法。
>
> 基线：Anbernic RG DS Plus / BananaOS 0.6.0 / kernel `7.2.7-banana` / 双 1024×768 DSI 屏；
> RG DS 为双 640×480 屏，逻辑坐标仍按 1024×768 设计，由 DRM/KMS 读到的面板尺寸做缩放。
> 当前主线：`1.1.4`（`main`）。先读 [`README.md`](README.md) 和 [`BANANAOS.md`](BANANAOS.md)，
> 再读这份文件；`BANANAOS.md` 里的构建/运行契约仍然有效。

---

## 0. 先建立三个预期

1. **设备是唯一真相。** 宿主机编译通过、甚至宿主机渲染出截图，都不代表设备能跑。双屏
   DRM、EGL/GBM、libmpv、音频路由、触摸都必须在掌机上验。
2. **UI 改动要看到像素。** 这个项目对 1px 对齐、圆角、焦点框、文字基线很敏感。改完至少做
   一次设备截图或 GL readback，不要只凭代码判断。
3. **改头文件就全量重编。** 这不是建议，是硬约束；见 §2.2。

---

## 1. 平台契约（最容易浪费时间的地方）

### 1.1 必须从菜单/Ports/Store 启动

BananaOS 的 `banana-ui` 在菜单阶段持有 DRM master，启动 Port/Store 应用时才释放。所以：

- 在 SSH 里直接跑 `bin/bilinana`，会看到 `banana drm: SET_MASTER: ...`，两块屏不会亮；
- 正确做法是写 Ports 入口，或远程触发菜单启动：

  ```sh
  printf '%s\n' /data/roms/ports/Bilinana.sh > /run/banana/launch
  ```

- 新增/修改 Ports 入口后，菜单不一定立刻刷新。重启 `banana-ui`（init 会重新拉起
  `banana-ui-session`），或者直接用上面的 `/run/banana/launch`。
- 菜单 → 应用的交接约 0.7–0.8 s；应用退出 → 菜单约 0.28–0.30 s。日志里这段时间的 `ERROR:
  Could not restore CRTC` 是 SDL/KMS 退出时的常见噪音，不代表崩溃。

### 1.2 显示拓扑

- `DSI-1` = 下屏，`DSI-2` = 上屏；RG DS Plus 为 1024×768，RG DS 为 640×480（逻辑布局仍按 1024×768，present 时按面板实际模式缩放）。
- 应用内没有 Wayland/X 合成器；`BananaDrm` 直接拿两块 CRTC。
- 下屏 UI 的软件画布是 **1024×1536**（上半屏内容 + 下半屏内容拼在一起），`presentUI()`
  再按行拆到两块 dumb buffer。不要把它当成 1024×768。
- 同一时刻只能有一个 DRM master。**不要在 BANANA 路径里保留 SDL 窗口**：P1 的
  `SDL_BANANA_PANELS=stack` 会和 P2 的 EGL/GBM 抢 master。`platform.cpp` 里 BANANA 后端
  用 `SDL_VIDEODRIVER=dummy`，显示完全交给 `BananaDrm`。

### 1.3 EGL/GBM 的初始化顺序

`BananaDrm::init()` 的顺序是硬性的：

```text
open /dev/dri/card0
  -> findPanels()
  -> initEgl()          // 上屏 EGL/GBM
  -> initEglBottom()    // 下屏 EGL/GBM
  -> DRM_IOCTL_SET_MASTER
  -> makeBuffers() / setMode()
```

**先 EGL、后 SET_MASTER。** 先拿 master 再建 EGL surface，`eglCreateWindowSurface` 会失败。
另外 EGL config 必须带 `EGL_ALPHA_SIZE, 8`，否则会拿到 `0x3009 EGL_BAD_MATCH`。这两条都
是实测踩出来的，不是理论。

### 1.4 下屏背光/面板电源

- 部分固件在移交 Store 应用前会把面板留在低功耗状态，并写 `/run/banana/panel-off`。
  `store/launch.sh` 会读这个文件、把对应 `bl_power` 写 0、再删掉它。
- 下屏还会被 BananaOS 的 idle timer 关掉。应用侧不要假设“启动时亮着就一直亮着”。
- 如果下屏黑但上屏正常，先查 `/sys/class/backlight/*/bl_power` 和
  `/run/banana/backlight-bottom`，不要先怀疑 GL。

### 1.5 输入

`retrogame_joypad` 的键码和 Linux 习惯的 A/B 是**反的**：

| 物理键 | key code | 备注 |
|---|---:|---|
| B | 304 | `BTN_SOUTH`，但 BananaOS DTS 标成 `BTN-B` |
| A | 305 | `BTN_EAST`，标成 `BTN-A` |
| X | 307 | |
| Y | 308 | |
| L1 / R1 | 310 / 311 | |
| L2 / R2 | 312 / 313 | |
| SELECT / START | 314 / 315 | |
| MODE / Quit | 316 | |

`platform.cpp` 里有两套 keymap：`BANANA` 这套是给 RG DS Plus 的，另一套是旧后端，别改错。
触摸坐标是 0..1023 / 0..767（下屏）。实体音量键由 `bananad` 处理，应用只能轮询
`/usr/libexec/banana/volume`（§3.3）。

---

## 2. 构建与链接

### 2.1 目标与源码集

- 工具链：Zig 0.17.1，target `aarch64-linux-gnu.2.41`，glibc 2.41。
- 必须 `-DBANANA`。
- BANANA 构建**不要**编 `wlview.cpp`、`xdg-shell-protocol.c`；它们属于上游 Wayland 路径。
- 源码列表见 `BANANAOS.md`。新增 `.cpp` 时同时改 `Makefile` / 打包脚本，别只改一处。
- 链接需要：`-lmpv -lSDL2_ttf -lSDL2 -lfreetype -lssl -lcrypto -lz -lEGL -lGLESv2 -lgbm
  -ldrm -lm -ldl -lpthread`，`-Wl,-rpath,'$ORIGIN/../lib/mpv' -Wl,-rpath,/usr/lib -no-pie`。

### 2.2 头文件/结构体一变，必须全量重编

**症状：** 应用能启动，首页加载后抛 `std::overflow_error: __next_prime overflow`，或
`Canvas::fill` 里随机崩溃。

**原因：** 只重编了 `app.cpp`，但 `App`/`InputState`/`Canvas` 的布局已经变了；其他 `.o`
仍按旧偏移读写，内存被踩坏。`__next_prime overflow` 只是症状，不是 STL 的问题。

**修法：** 改 `app.h`、`platform.h`、`ui.h`、`video.h` 等任何被多个 TU 包含的结构头后，
删掉 `build/obj` 全量重编。别做“只编改过的文件”的增量构建。

### 2.3 运行库与桩

Store 包是自包含的：

```text
Bilinana/
  bin/bilinana
  launch.sh
  VERSION
  fonts.conf
  assets/       # 字体、图标、CA、emoji
  lib/mpv/      # libmpv + FFmpeg
  lib/ass/      # libass/fontconfig/fribidi/harfbuzz...
  lib/stubs/    # libpulse/libxkbcommon/libwayland-cursor 等空桩
  data/ cache/  # 跨更新保留
```

- `libass.so.9`、`libpulse.so.0`、`libxkbcommon.so.0`、`libwayland-cursor.so.0`、
  `libwayland-egl.so.1` 可以用空桩；
- **`libwayland-client.so.0` 不能桩**：libmpv 初始化会调 `wl_list_init` 并引用
  `wl_*_interface` 数据符号，必须放真的 Ubuntu arm64 库；
- 弹幕要真 libass + fontconfig + 字体；只放桩会“有字幕轨但屏幕无字”。

### 2.4 无头/截图构建

- `--shot` 会设置 `BILIRGDS_NO_PANELS=1`，走 SDL dummy，无头也能渲染一帧；
- 设备上做 UI 回归时优先用 GL readback / `BILIRGDS_GLES_DUMP`，比拍屏更准；
- 不要把 `dist/`、`build/`、`store/runtime/` 提交进仓库。

---

## 3. 媒体链路（视频、音频、弹幕）

### 3.1 硬解不存在，别再试了

BananaOS 0.6.0 的内核是 `# CONFIG_MEDIA_SUPPORT is not set`：

- 没有 `/dev/video*`、`/dev/media*`、`/dev/mpp_service`、`/dev/rkvdec`；
- `v4l2request` 在自带 libmpv 里根本没编；
- `rkmpp` 能列出 `h264_rkmpp`，但 `Could not create device`；
- `hwdec=auto` 最终回退软解。

所以 `video.cpp` 固定 `hwdec=no`，`playurl.cpp` 用 `BILIRGDS_SOFT_DECODE=1` 给 AVC 更高
分（AVC 100 / HEVC 60/40 / AV1 10），720p AVC 是推荐档。要硬解必须换内核 + 重编
libmpv，不是改一个 mpv 参数。详见 `docs/hardware-decode-verification.md`（工作区）。

### 3.2 DASH 音频必须等 file-loaded

B 站 DASH 的音频是独立 `.m4s`。两个坑：

1. **`mpv_set_option_string("audio-file")` 不生效**。正确做法是 `audio-add <url> select`。
2. **`audio-add` 不能在 `loadfile` 还没完成时调用**。否则返回 `-12`，日志
   `libmpv audio-add=-12`，表现就是“有的视频没声音”。

`video.cpp` 的做法：把音频 URL 存进 `pendingAudio`，等 `MPV_EVENT_FILE_LOADED` 再
`audio-add`；`seek`、`sub-add` 同理，都等 file-loaded。修好后日志应是：

```text
libmpv audio-add=0 (ok)
● Audio (aac)
[ao/alsa] starting AO
```

### 3.3 音量走 BananaOS 脚本

不要用 `amixer Master`（BananaOS 上没有这个 control）。正确路径：

```sh
/usr/libexec/banana/volume get
/usr/libexec/banana/volume set <0-100>
```

`volume.cpp` 先走这个脚本，失败才回退 `amixer`。实体音量键由 `bananad` 改系统音量，
应用要每 0.5 s 轮询一次，才能让下屏音量条跟着实体键更新。

### 3.4 弹幕与字体

- `sub-font-provider=fontconfig`，并设置 `FONTCONFIG_FILE=$ROOT/fonts.conf`；
- `fonts.conf` 用相对 `assets/fonts` 和 `cache/fontconfig`，保证安装到任意路径都能用；
- 字体至少 WQY Micro Hei + DejaVu Sans；个别生僻符号（如 `0x301C`、`0x2591`）仍可能缺字，
  这通常是字体覆盖问题，不是 ASS 解析坏了。

### 3.5 网络

- libmpv/FFmpeg 的 TLS 需要 CA；包里带 `assets/ca-certificates.crt`，必要时设
  `SSL_CERT_FILE`；
- B 站取流要 `Referer`/`User-Agent`；`playurl.cpp` 已处理，别在别处另起一套请求头。

---

## 4. GPU 合成器（1.1 的核心，也是最容易回归的部分）

### 4.1 工作方式

- 下屏：`EGL/GBM` surface + GLES2 shader，把内容拆成 RGBA 层：
  `top` / `cards` / `chrome` / `comments` / `progress` / full-page；
- 每层有 `version`，只有 version 变化才重新上传纹理；
- 纯滚动只改纹理采样偏移，不重画整页；
- 上下屏各自 page flip，最后统一 `waitFlips()`；
- 环境变量：
  - `BILIRGDS_GLES_COMPOSITE=1` 启用下屏 GPU 合成；
  - `BILIRGDS_GLES_SKIP_SOFTWARE=1` 跳过软件下屏绘制（测性能用）；
  - `BILIRGDS_GLES_LAYERS=1` / `BILIRGDS_DUMP_LAYERS=1` 导出层做诊断；
  - `BILIRGDS_GLES_DUMP=/path.ppm` 导出 GPU 合成结果；
  - 没有 EGL/GBM 或层未就绪时，自动回退软件路径。

### 4.2 已踩过的坑（按症状查）

#### 上屏在播放时打开评论会闪

**原因：** 下屏 GL 合成把 bottom context 留成了 current，`presentVideo()` 直接调
`duo::bananaMpvRender`，libmpv 把视频画到了错误的 context/surface。
**修法：** `presentVideo()` 里先 `eglMakeCurrent(top)`，再调用 libmpv 的 GL callback。

#### 播放页上屏在视频和缓存预览之间来回跳

**原因：** 播放分支仍然每帧 `presentTopGles()` 画缓存预览。
**修法：** Player 页跳过 top GL 预览；播放期间上屏归视频路径所有。

#### GL 层颜色发红/通道错位

**原因：** `SDL_RenderReadPixels(..., SDL_PIXELFORMAT_RGBA8888, ...)` 在这个软件渲染器上
返回的是 packed `0xRRGGBBAA`，小端字节序是 `A,B,G,R`，不是直觉的 `R,G,B,A`。
**修法：** `gles_layer.cpp` 的 `readTextureLayer()`/`readCanvasLayer()` 统一规范成
byte-order RGBA 再上传。

#### `waitFlips()` 每次多等 100ms

**原因：** 按 `sizeof(struct drm_event)` 遍历 DRM event buffer，而实际事件长度在
`drm_event.length` 里。
**修法：** 用 `e->length` 前进；无效长度就 break。

#### 帧率只有 ~21fps（GPU 已经工作了）

**原因：** 上下屏各发一次 flip 并各自等待 vblank，两次同步等待串行。
**修法：** 两块屏先都发 flip，再 `waitFlips(2)` 一次 drain；Home 连续滚动随后到
56fps / 16.9ms。

#### 设置页已经登录，却一直显示未登录头

**原因（两个）：**
1. GL present 守卫仍要求 cards 层有效，full-page 层被捕获但从来没 present；
2. full-page 的 key 只包含输入/行选中，不包含异步登录后的 account/stats，所以登录完成后
   仍复用旧层。
**修法：** 守卫接受 `glesFullPage`；key 加入 login/account/stats/settings 值。

#### 播放页每秒重建整页 chrome

**原因：** `pos`（播放进度）在 chrome key 里，进度每秒变一次，整个播放页层被重烘。
**修法：** chrome 去掉 `pos`；进度/时间/统计拆成 1024×768 透明 overlay，最后混合。
播放页评论区因此能稳定在 56fps。

#### 动态页触摸被“吃掉”

**原因：** 动态页的 handler 调得太晚，`touchDragActive` 先进入固定网格分支，
`touchListFor(kind=5/6)` 失败后清掉拖动并 return。
**修法：** 动态页触摸在通用网格拖动分支**之前**分发；分P/推荐同理（kind 7/8）。

#### 从设置页按 B 返回，首页视频压在设置页上

**原因：** 页面切换没有让 GPU 层失效。B 直接退出设置后，旧 full-page 层还在。
**修法：** 页面变化时 invalidate 相关层；设置页的 key 也包含 page/rail/zone/clock。

#### 层重建后的第一帧很慢

这是预期行为：第一帧要用 CPU 把卡片条/评论画一遍再上传纹理。稳态滚动才是 16.9ms。
不要拿“刚切页那一帧”的耗时判断性能回退。

### 4.3 性能基线（RG DS Plus 实测）

```text
Home 连续滚动：56fps / 16.9ms（render 5.7ms + present 11.0ms）
播放页评论滚动：56fps / 16.9ms
设置页静态：frame ~17.7ms（空闲时 FPS 低是正常的，因为没有新帧）
软件回退：约 25–30ms/帧
```

如果新改动让稳态明显偏离这个量级，先查是否每帧重建层、是否多了一次同步 flip、是否把
动态内容放进了静态 key。

---

## 5. 打包、版本与发布

### 5.1 版本

- `VERSION` 是唯一版本源；`store/VERSION` 必须一致。
- 1.1.4 起，设置/关于页从安装目录的 `VERSION` 读取版本，不再硬编码。改版本时只改文件，
  不要再写死字符串。
- 发版要同时更新：`VERSION`、`store/VERSION`、`CHANGELOG.md`、`README.md`（版本/Release
  链接）、`store/catalog-entry.json` 的 `releasedate`，再打 `vX.Y.Z`。

### 5.2 Store 包

- Store 安装到 `/data/store/apps/bilinana`，启动脚本是 Store 生成的
  `/data/store/tiles/Bilinana.sh`；**不是 Ports**。手动 Ports 安装只用于调试。
- `store/launch.sh` 负责设置 `BILIRGDS_ROOT/DATA/CACHE`、软解、GPU 开关、
  `FONTCONFIG_FILE`、`LD_LIBRARY_PATH`，并恢复被固件关掉的面板。
- 包内 `data/`、`cache/` 跨更新保留；升级逻辑不要清掉它们。
- 校验/打包：`store/package.sh`、`store/validate.sh`；发布资产命名
  `Bilinana-X.Y.Z-aarch64.zip`。
- catalog 合并是上游动作；本地 `store/bilinana` 分支（BananaLinux fork）已经维护到
  1.1.4。合并后，新版本只需要新 tag + 同名资产即可出现在 Store。

### 5.3 分支约定

`store/README.md` 里的约定：

- `main`：Store-ready 稳定线；
- `develop`：下个版本集成；
- `feature/*` / `fix/*`：单一改动；
- `release/x.y`：稳定化 + 打 tag。

GPU 合成器是在 `perf/gles-ui` 上分阶段做的，验证完才合回 `main`。大改不要直接堆在
`main` 上。

---

## 6. 设备调试工具箱

### 6.1 连接

```sh
./testbed/find-device.py                 # 局域网扫描
./testbed/connect.sh <IP> 'uname -a'
```

设备 IP 是 DHCP，会变（历史上 .50 → .6 → .19 → .29 → .62）；不要写死。SSH 是 dropbear
root + 公钥，没有 sftp-server：

```sh
scp -O file root@<IP>:/path/            # 或
ssh root@<IP> 'cat > /path/file' < file
```

### 6.2 部署

- 覆盖正在运行的二进制会 `Text file busy`：先停应用，再部署；
- 更稳的做法是传到 `newbin`，`mv` 覆盖；
- 停应用用 `killall bili-banana` 或 `pkill -x bili-banana`；**不要用
  `pkill -f bili-banana`**，模式会匹配到 SSH 命令行本身，把当前 shell 杀掉。

### 6.3 日志

```text
/data/bili-test/bili-banana.log   应用日志（DRM/GL/输入/页面）
/data/bili-test/mpv.log           libmpv 日志（音频/字幕/解码）
```

关键日志行：

```text
banana drm: ready top DSI-2 1024x768 bottom DSI-1 1024x768
banana drm: bottom EGL/GBM ready 1024x768
libmpv audio-add=0 (ok)
[ao/alsa] starting AO
sub-add ... ok
```

### 6.4 截图/回读

```sh
# 无头
BILIRGDS_NO_PANELS=1 ./bin/bilinana --shot out.bmp

# 设备：导出 GL 合成结果
BILIRGDS_GLES_DUMP=/data/bili-test/gles.ppm ./bin/bilinana
```

PPM 可以直接拉到 Mac 上看；比拍屏更能确认通道/层序问题。

### 6.5 功耗/温度

合盖、开屏、音量、Wi-Fi 的实测数据在工作区 `docs/power-test-*.md`。改渲染策略后如果
怀疑耗电，复测 `current_avg × voltage_avg`，不要凭感觉。

---

## 7. 已知限制（不要再花时间“发现”）

- 硬解不可用；720p AVC 软解是现实上限，1080p60/4K/HEVC 不现实；
- 1 GB RAM，libmpv demuxer cache + 封面/评论层要控制；长时间运行 RSS 会涨，但不是
  无限线性泄漏；
- 双屏刷新率不对称：上屏 60fps，下屏按需/4Hz 级别；不要假设两边同帧；
- 没有 Wayland/PulseAudio；音频只走 ALSA/banana_eq；
- 个别字体缺字；
- Store catalog 仍需上游合并；
- 上游 B 站接口会变；匿名清晰度经常只有 512×384/480p，卡顿不一定是移植问题。

---

## 8. 提交前的检查清单

- [ ] `git status` 干净，分支正确；没有把 `build/`、`dist/`、`store/runtime/` 加进来。
- [ ] 改了结构头 → 全量重编，而不是增量。
- [ ] 设备上从菜单启动，双屏都亮，退出能回菜单。
- [ ] 视频：有画面、有声音、有弹幕；日志有 `audio-add=0`。
- [ ] 音频：实体音量键能改下屏音量条。
- [ ] UI：至少一张设备截图/GL readback；焦点框、圆角、文字基线没有回归。
- [ ] 版本相关：`VERSION`、`store/VERSION`、CHANGELOG、README 同步。
- [ ] 没有把 cookie/token/二维码内容打进日志或提交。
- [ ] 没有被明确要求时，不 push 到 `main`、不打 tag、不发 Release。
