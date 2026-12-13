---
name: bilinana-dev
description: 在 BananaOS / Anbernic RG DS Plus 上开发、调试、打包或发布 Bilinana 时使用；覆盖双屏 DRM/EGL、libmpv 媒体链路、GPU 合成器、内存窗口缓存和 Store 发布。
---

# Bilinana 开发手册

Bilinana 是 RG DS Plus / BananaOS 上的 B 站客户端。先读 `AGENTS.md`（详细踩坑记录）、
`BANANAOS.md` 和 `README.md`；本 skill 是快速路径，重点放在最容易回归的地方。

## 三条硬约束

1. **设备是唯一真相。** 宿主机编译通过、无头渲染出截图，都不代表双屏 DRM、EGL/GBM、
   libmpv、ALSA 和触摸能在掌机上工作。
2. **改结构头就全量重编。** 改 `app.h`、`platform.h`、`ui.h`、`video.h` 等被多个 TU
   包含的结构头后，删掉 `build/obj` 重编。只编改动文件会让旧 `.o` 按旧偏移读写，表现为
   `std::overflow_error: __next_prime overflow` 或 `Canvas::fill` 随机崩溃。
3. **UI 改动要看到像素。** 这个项目对 1px 对齐、圆角、焦点框和文字基线敏感。至少做一次
   设备截图或 GL readback。

## 启动与显示

- 必须从菜单 / Ports / Store 启动。`banana-ui` 在菜单阶段持有 DRM master，直接 SSH 跑
  `bin/bilinana` 会 `SET_MASTER` 失败，两块屏不亮。
- 触发 Port：`printf '%s\n' /data/roms/ports/Bilinana.sh > /run/banana/launch`。
- `DSI-1` = 下屏，`DSI-2` = 上屏，均 1024×768。
- 下屏软件画布是 **1024×1536**（上下半屏拼在一起），`presentUI()` 再按行拆到两块
  dumb buffer；不要把它当 1024×768。
- 同一时刻只能有一个 DRM master。BANANA 后端里不要保留 SDL 窗口；`platform.cpp` 用
  `SDL_VIDEODRIVER=dummy`，显示完全交给 `BananaDrm`。
- `BananaDrm::init()` 顺序是硬性的：
  `open /dev/dri/card0 -> findPanels -> initEgl -> initEglBottom ->
  DRM_IOCTL_SET_MASTER -> makeBuffers/setMode`。
  **先 EGL、后 SET_MASTER**；反过来 `eglCreateWindowSurface` 会失败。
- EGL config 必须带 `EGL_ALPHA_SIZE, 8`，否则会拿到 `0x3009 EGL_BAD_MATCH`。
- 下屏黑、上屏正常时先查 `/sys/class/backlight/*/bl_power` 和
  `/run/banana/backlight-bottom`，不要先怀疑 GL。`store/launch.sh` 会处理
  `/run/banana/panel-off`。
- A/B 键位和 Linux 习惯相反：B=304、A=305、X=307、Y=308、L1=310、R1=311、L2=312、
  R2=313、SELECT=314、START=315、MODE=316。`platform.cpp` 里 BANANA 的 keymap 不要改错。
- 触摸坐标 0..1023 / 0..767；实体音量键由 `bananad` 处理，应用轮询
  `/usr/libexec/banana/volume`。

## 构建

- Zig 0.17.1，target `aarch64-linux-gnu.2.41`，必须 `-DBANANA`。
- BANANA 构建不要编 `wlview.cpp`、`xdg-shell-protocol.c`（上游 Wayland 路径）。
- 新增 `.cpp` 时同时改 `Makefile` / 打包脚本，不要只改一处。
- 链接：`-lmpv -lSDL2_ttf -lSDL2 -lfreetype -lssl -lcrypto -lz -lEGL -lGLESv2 -lgbm
  -ldrm -lm -ldl -lpthread`，rpath 用 `$ORIGIN/../lib/mpv` 和 `/usr/lib`，`-no-pie`。
- Store 包是自包含的：`bin/`、`assets/`、`lib/mpv`、`lib/ass`、`lib/stubs`、`data/`、
  `cache/`、`fonts.conf`。
- `libpulse`、`libxkbcommon`、`libwayland-cursor`、`libwayland-egl` 可以用空桩；
  **`libwayland-client.so.0` 不能桩**，libmpv 初始化会引用 `wl_list_init` 和
  `wl_*_interface` 数据符号，必须放真的 Ubuntu arm64 库。
- 弹幕需要真 libass + fontconfig + 字体；只放桩会出现“有字幕轨但屏幕无字”。

## 媒体链路

- **硬解不存在。** 内核 `# CONFIG_MEDIA_SUPPORT is not set`，没有 `/dev/video*`、
  `/dev/media*`、`/dev/mpp_service`、`/dev/rkvdec`；`rkmpp` 能列出 `h264_rkmpp` 但
  `Could not create device`。`video.cpp` 固定 `hwdec=no`，`playurl.cpp` 用
  `BILIRGDS_SOFT_DECODE=1` 给 AVC 更高分；720p AVC 是现实上限。
- DASH 音频是独立 `.m4s`：
  1. `mpv_set_option_string("audio-file")` 不生效；用 `audio-add <url> select`。
  2. `audio-add` 必须等 `MPV_EVENT_FILE_LOADED`，否则返回 `-12`，表现为“有的视频没声音”。
  3. `pendingAudio` 保存 URL；`seek`、`sub-add` 同样等 file-loaded。
  修好后日志应是 `libmpv audio-add=0 (ok)`、`[ao/alsa] starting AO`。
- 音量走 `/usr/libexec/banana/volume get/set`，不要 `amixer Master`；每 0.5s 轮询，
  让实体音量键能更新下屏音量条。
- 弹幕：`sub-font-provider=fontconfig`，`FONTCONFIG_FILE=$ROOT/fonts.conf`；字体至少
  WQY Micro Hei + DejaVu Sans。个别符号缺字通常是字体覆盖问题，不是 ASS 解析坏了。
- 网络：包里带 `assets/ca-certificates.crt`，必要时设 `SSL_CERT_FILE`；B 站取流要
  `Referer`/`User-Agent`，`playurl.cpp` 已处理，不要另起一套请求头。

## GPU 合成器

下屏用 EGL/GBM + GLES2 shader，把内容拆成 RGBA 层：`top`、`cards`、`chrome`、
`comments`、`progress`、`full-page`。每层有 `version`，只有 version 变化才重传纹理；
纯滚动只改采样偏移。

常用诊断开关：

```text
BILIRGDS_GLES_COMPOSITE=1     启用下屏 GPU 合成
BILIRGDS_GLES_SKIP_SOFTWARE=1 跳过软件下屏绘制（测性能）
BILIRGDS_GLES_LAYERS=1        导出层信息
BILIRGDS_DUMP_LAYERS=1        导出层
BILIRGDS_GLES_DUMP=/path.ppm 导出 GPU 合成结果
```

没有 EGL/GBM 或层未就绪时自动回退软件路径。

按症状查：

- **播放时打开评论，上屏闪**：下屏 GL 把 bottom context 留成 current，`presentVideo()`
  直接调 `duo::bananaMpvRender`，视频画到错误 context。修法：`presentVideo()` 先
  `eglMakeCurrent(top)` 再调 libmpv GL callback。
- **播放页上屏在视频和缓存预览间跳**：播放分支仍在每帧 `presentTopGles()`。Player 页
  跳过 top GL 预览，播放期间上屏归视频路径。
- **GL 层颜色发红/通道错位**：`SDL_RenderReadPixels(..., SDL_PIXELFORMAT_RGBA8888, ...)`
  在这个软件渲染器上返回 packed `0xRRGGBBAA`，小端字节序是 `A,B,G,R`。修法：
  `gles_layer.cpp` 的 `readTextureLayer()` / `readCanvasLayer()` 统一规范成 byte-order
  RGBA 再上传。
- **`waitFlips()` 每次多等 100ms**：按 `sizeof(struct drm_event)` 遍历，实际长度在
  `drm_event.length`。用 `e->length` 前进；无效长度就 break。
- **GPU 已工作但只有 ~21fps**：上下屏各发一次 flip 并各自等 vblank，串行。修法：两块屏
  先都发 flip，再 `waitFlips(2)` 一次 drain；Home 连续滚动可到 56fps / 16.9ms。
- **设置页已登录仍显示未登录头**：GL present 守卫只认 cards 层，full-page 层从未
  present；且 full-page key 不含异步登录后的 account/stats。修法：守卫接受
  `glesFullPage`，key 加入 login/account/stats/settings 值。
- **播放页每秒重建整页 chrome**：`pos` 在 chrome key 里，进度每秒变一次就重烘整页。
  修法：chrome 去掉 `pos`，进度/时间/统计拆成 1024×768 透明 overlay 最后混合。
- **动态页触摸被吃掉**：动态页 handler 调得太晚，`touchDragActive` 先进入固定网格分支，
  `touchListFor(kind=5/6)` 失败后清拖动并 return。修法：动态页触摸在通用网格拖动分支
  **之前**分发；分P/推荐同理（kind 7/8）。
- **从设置按 B 返回，首页视频压在设置页上**：页面切换没让 GPU 层失效。修法：页面变化时
  invalidate 相关层；设置页 key 包含 page/rail/zone/clock。
- **层重建后第一帧很慢**：预期行为。第一帧要用 CPU 重画卡片/评论再上传，稳态滚动才是
  16.9ms；不要拿切换帧判断性能回退。

性能基线（RG DS Plus 实测）：Home 连续滚动 56fps / 16.9ms（render 5.7ms + present
11.0ms）；播放页评论滚动 56fps；设置页静态 frame ~17.7ms；软件回退约 25–30ms/帧。

## 内存与最近的回归（1.1.5 / 1.1.6）

1.1.5 修复了反复刷新 Home 或加载很多搜索页后的 OOM。原因是 cards 层纹理高度等于整个
累积列表，列表越长纹理越大。现在：

- `gridStripTexture` / `GridStripCache` 只缓存**可见行窗口**；GPU 层高度是 viewport，
  不是整张列表。
- Home / Search / History / Favorites 共用这套窗口缓存。
- `kMaxHomeCards = 600`、`kMaxSearchCards = 900`；`appendUnique` 去重，达到上限后停止
  翻页并提示。
- 失败页停止该 feed，不再每帧重试同一页；去重从 O(n²) 改为 hash。
- `gles_layer.cpp` 增加护栏：`kMaxSide = 4096`（Mali-G52 的 `GL_MAX_TEXTURE_SIZE`）、
  `kMaxBytes = 24 << 20`；超限层拒绝创建并回退软件路径，而不是上传一张注定失败的纹理。

设备实测：900 条搜索结果、Home 477 张卡（API 停在第 28 页）、cards 层 884×1347、
RSS ~140MB，无崩溃；修复前 226 张卡就超过 250MB。改缓存策略后必须复测大列表滚动和 RSS。

## 发布

- `VERSION` 是唯一版本源，`store/VERSION` 必须一致；当前 1.1.6。1.1.4 起设置/关于页从
  安装目录 `VERSION` 读取，不要再硬编码。
- 发版同步：`VERSION`、`store/VERSION`、`CHANGELOG.md`、`README.md`、
  `store/catalog-entry.json` 的 `releasedate`、`BANANAOS.md`，再打 `vX.Y.Z`。
- Store 安装到 `/data/store/apps/bilinana`，启动脚本由 Store 生成
  `/data/store/tiles/Bilinana.sh`，不是 Ports；Ports 只用于调试。
- `store/launch.sh` 负责 `BILIRGDS_ROOT/DATA/CACHE`、软解、GPU 开关、`FONTCONFIG_FILE`、
  `LD_LIBRARY_PATH` 和面板恢复；包内 `data/`、`cache/` 跨更新保留。
- `store/package.sh` + `store/validate.sh`；资产命名
  `Bilinana-X.Y.Z-aarch64.zip`。
- 分支约定：`main` 稳定线，`develop` 下版本，`feature/*` / `fix/*` 单一改动，
  `release/x.y` 稳定化 + tag；大改不要直接堆 `main`。
- Store catalog 合并是上游动作；本地 `store/bilinana` 分支（BananaLinux fork）已维护到
  1.1.4。未被明确要求时不要 push `main`、不要打 tag、不要发 Release。

## 调试

```sh
./testbed/find-device.py
./testbed/connect.sh <IP> 'uname -a'
scp -O file root@<IP>:/path/           # 没有 sftp-server
ssh root@<IP> 'cat > /path/file' < file
```

- 覆盖运行中的二进制会 `Text file busy`：先停应用，或传 `newbin` 再 `mv`。
- 停应用用 `killall bili-banana` / `pkill -x bili-banana`；**不要 `pkill -f`**，模式会
  匹配 SSH 命令行本身。
- 日志：`/data/bili-test/bili-banana.log`、`/data/bili-test/mpv.log`。
- 关键行：`banana drm: ready top DSI-2 1024x768 bottom DSI-1 1024x768`、
  `bottom EGL/GBM ready 1024x768`、`libmpv audio-add=0 (ok)`、`[ao/alsa] starting AO`。
- 截图：`BILIRGDS_NO_PANELS=1 ./bin/bilinana --shot out.bmp`；设备上优先
  `BILIRGDS_GLES_DUMP=/data/bili-test/gles.ppm`，比拍屏更能确认通道/层序。
- 设备 IP 是 DHCP（历史上 .50 → .6 → .19 → .29 → .62），不要写死。

## 已知限制

- 硬解不可用；720p AVC 软解是上限，1080p60/4K/HEVC 不现实。
- 1GB RAM：libmpv demuxer cache、封面/评论层要控制；长时间运行 RSS 会涨，但不是无限
  线性泄漏。
- 双屏刷新率不对称：上屏 60fps，下屏按需/4Hz 级；不要假设同帧。
- 没有 Wayland/PulseAudio；音频只走 ALSA/banana_eq。
- 个别字体缺字；B 站接口会变，匿名清晰度经常只有 512×384/480p，卡顿不一定是移植问题。
- Store catalog 仍需上游合并。
