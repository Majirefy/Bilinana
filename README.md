# Bilinana

> Store line: **v1.0.0** (frozen 2026-12-05). Branch/version rules and the
> BananaOS Store package are documented in [store/README.md](store/README.md).
> Run `store/package.sh` to build `dist/Bilinana-1.0.0-aarch64.zip`.



**Anbernic RG DS Plus 上的原生 B 站双屏客户端**：上屏放视频/封面预览，下屏放完整的浏览、搜索、播放控制与评论。
不是 Android 套壳，也不是单窗口拉伸，而是直接基于 **Wayland + SDL2 离屏画布 + wl_shm 双 surface** 写的 C++17 原生应用。

当前版本：**1.0.0**

每张图为上下屏对照：上方是 1024×768 上屏，下方是 1024×768 下屏。

| **首页 · 推荐流** | **播放控制台 · 控制与评论** |
|:---:|:---:|
| [![首页](docs/screenshots/home.png)](docs/screenshots/home.png) | [![播放控制台](docs/screenshots/player.png)](docs/screenshots/player.png) |
| 上屏焦点视频预览；下屏六个一级 tab、三列卡片与焦点环 | 上屏视频画面；下屏播放控制、清晰度/倍速、简介与评论 |

| **搜索 · 四栏结果** | **关注动态 · 左时间线 / 右评论** |
|:---:|:---:|
| [![搜索](docs/screenshots/search.png)](docs/screenshots/search.png) | [![动态](docs/screenshots/dynamic.png)](docs/screenshots/dynamic.png) |
| 视频 / UP主 / 番剧影视 / 直播，L1/R1 切换 | 视频、图文与转发动态嵌套；右侧对应评论区与楼中楼 |

| **直播 · 上屏画面 / 下屏弹幕** | **设置 · 账号 / 直播清晰度 / 性能角标** |
|:---:|:---:|
| [![直播](docs/screenshots/live.png)](docs/screenshots/live.png) | [![设置](docs/screenshots/settings.png)](docs/screenshots/settings.png) |
| 直播间实时画面；下屏两栏弹幕、LIVE 信息与性能角标 | 扫码登录、头像/关注/粉丝/获赞、直播默认清晰度与角标开关 |

## 功能特性

### 上屏
- 浏览态展示封面、标题、UP 主、播放量、简介、标签与焦点视频的高清预览。
- 播放时由独立 `mpv` 进程全屏接管，支持 **rkmpp 硬解 + dmabuf-wayland 零拷贝**（点播）。
- 上屏右上角可显示 `FPS / CPU / MEM / CACHE / BIT / DROP` 性能角标，可在设置页关闭。
- 直播竖屏时视频整体顺时针旋转 90° 后显示。

### 下屏浏览
- **首页**：推荐 / 热门 / 排行 / 番剧 / 影视 / 直播 六个一级 tab，真实接口、三列卡片、焦点环、接近底部自动续页。
- **动态**：左侧关注动态时间线（视频 / 图文 / 转发嵌套），右侧对应动态评论区；图片大图、转发视频、楼中楼。
- **搜索**：视频 / UP主 / 番剧影视 / 直播四栏，L1/R1 切换；中文拼音输入法、候选分页、搜索历史与热门词。
- **历史 / 收藏**：登录后加载 B 站历史与默认收藏夹；从播放页返回保留原焦点与滚动位置。
- **设置**：账号卡片（扫码登录 / 头像 / 关注 / 粉丝 / 获赞）、默认清晰度、直播默认清晰度、性能角标、弹幕、缓存与关于。
- 全列表支持手柄焦点、左摇杆移动、触摸命中与滚动。

### 播放控制台
- 左侧：标题、UP、播放量、进度、传输键、清晰度 / 倍速 / 弹幕 / 音量 / 弹幕区域。
- 右侧：**简介 / 评论 / 分P / 推荐** 四栏，L1/R1 切换，左摇杆滚动，SELECT 执行。
- 简介页：封面、UP 行、关注 / 点赞 / 投币 / 收藏、全文简介、视频信息；短简介自动沉底布局。
- 评论：真实头像、Lv、B 站表情、楼中楼展开与分页、点赞数；长评论按实际行数滚动。
- 播放：720P60 / 1080P30 / 1080P60 / 4K（HEVC 优先），清晰度“自动”按 4K 码率决定是否降到 1080P60。
- 历史同步与续播：每 12 秒向 B 站上报进度，重新打开从上次位置继续。
- 一键三连：**触控长按点赞**，抖动弹幕按钮，投币/收藏画进度环；点赞/收藏走真实接口，投币因风控只做本机伪状态。

### 番剧 / 影视 / 直播
- 番剧/影视：系列详情、评分、全话数、选集、切集取流、按当前集加载评论；区域限制会显示 B 站错误。
- 直播：FLV+AVC 优先（首帧约 1 秒），横屏 / 竖屏两种布局；下屏两栏实时弹幕（左旧右新，20 条或 3 秒刷新）。
- 直播默认 **超清 720P**，可在设置页改蓝光 / 原画；直播页按 Y 临时切换。

### 文本与资源
- 标题 / 评论 / 简介中的 Unicode emoji 使用 Twemoji 彩色位图渲染（ZWJ、肤色、国旗、keycap）。
- 中文搜索使用离线拼音词表，不依赖网络输入法。
- 封面、头像、大图缓存到 `cache/covers/`；弹幕 ASS 在停止/离开播放页时删除，启动时再清遗留；封面按修改时间限量 1800 张 / 120MB。

---

## 技术栈

- **语言**：C++17，少量 C（Wayland 生成协议）。
- **渲染**：SDL2 `offscreen` 视频驱动 + 软件渲染到 1024×1536 画布，再通过自写 `wl_shm` 双缓冲贴到两个 `xdg_toplevel`。
  - 真机上 `SDL_CreateRenderer` 创建 window renderer 会崩溃，因此使用离屏画布 + 两个全屏 surface；Weston 把两块屏当独立 output。
- **窗口系统**：Wayland（xdg-shell、wl_shm、wl_output、wl_seat），Weston 14。
- **输入**：Linux evdev（手柄、机身侧键）+ 共享读取触摸（不 grab）；三路输入统一到 `InputState`。
- **文本**：SDL2_ttf + FreeType + 文泉驿微米黑；emoji 走 Twemoji PNG。
- **网络**：OpenSSL socket 手写 HTTP/HTTPS；zlib 解压弹幕；B 站 wbi 签名。
- **播放**：独立 `mpv` 子进程 + Unix socket IPC；mpv 0.41 + FFmpeg 6.1（rkmpp）+ Rockchip MPP + libplacebo。
  - 点播：`dmabuf-wayland` + `rkmpp` 零拷贝。
  - 直播：`vo=gpu` + `rkmpp-copy`（FLV+AVC 路径），规避 dmabuf 与直播 FLV 的兼容问题。
- **二维码**：qrcodegen；**图片解码**：stb_image。

---

## 键位

> 设备：RG DS Plus；`A/B/X/Y` 为右侧四键，`L1/R1/L2/R2` 为肩键，`SELECT/START` 为中键。

### 浏览（首页 / 历史 / 收藏 / 动态）
| 按键 | 功能 |
| --- | --- |
| 十字键 / 左摇杆 | 移动焦点 / 滚动列表 |
| A | 打开视频 / 番剧 / 直播 |
| B | 返回上一级；在左侧 rail 上连按两次退出应用 |
| X | 刷新当前列表 |
| Y | 跳到搜索 |
| L1 / R1 | 切换一级 tab |
| START | 当前页面菜单 |

### 搜索
| 按键 | 功能 |
| --- | --- |
| A | 输入 / 确认 |
| B | 有内容先退格；空则退出搜索 |
| L1 / R1 | 候选词翻页 |
| SELECT | 中/英输入法切换 |
| Y | 上屏当前候选 |
| START | 提交搜索 |
| 十字键 | 在键盘 / 候选 / 结果间移动 |

### 播放控制台
| 按键 | 功能 |
| --- | --- |
| 十字键 | 只操作左侧功能区（传输键 / 清晰度 / 倍速 / 弹幕 / 音量 / 弹幕区域） |
| A | 播放 / 暂停；结束时从头重播 |
| B | 返回；关闭弹层 |
| X | 弹幕开 / 关 |
| L1 / R1 | 切换右栏：简介 / 评论 / 分P / 推荐 |
| 左摇杆 | 滚动右栏；在推荐 / 分P 中移动光标 |
| SELECT | 右栏确认：展开评论 / 打开推荐 / 切分P |
| L2 / R2 | 楼中楼上一页 / 下一页 |
| 触摸 | 进度、音量拖动、右栏 tab、评论按钮 |

### 动态
| 按键 | 功能 |
| --- | --- |
| 十字键上下 / 左摇杆 | 切换动态 |
| 十字键左右 | 在动态图片 / 转发视频之间选图 |
| A | 播放视频；图片打开大图 |
| B | 退出大图 / 返回 |
| SELECT | 展开或收起楼中楼 |
| L2 / R2 | 楼中楼翻页 |

### 直播
| 按键 | 功能 |
| --- | --- |
| B | 退出直播间，回到原焦点 |
| Y | 清晰度菜单：原画（1080P+）/ 蓝光（1080P）/ 超清（720P） |
| A | 应用清晰度 |
| 触摸 | 下屏滚动弹幕 |

### 设置
| 按键 | 功能 |
| --- | --- |
| 十字键上下 | 选择设置行 |
| A | 切换开关 / 进入修改 |
| 十字键左右 | 调整当前值 |
| START | 连按两次退出应用 |

---

## 已知限制

- 只验证了 **RG DS Plus（RK3568，双 1024×768，Weston 14）**；其他双屏掌机/桌面环境未回归。
- 依赖 B 站非公开 Web API；接口风控、`-352/-412`、地区限制会间歇出现，代码里做了回退但不保证长期稳定。
- 匿名播放通常只有 480P；1080P/4K 需要登录，登录态保存在设备本地 `data/session.ini`。
- 4K（HEVC/AVC）在 RK3568 上可能掉帧；1080P60 也可能因码率/网络抖动。4K 采用“窗口加载 → `file-loaded` → DSI-1 全屏”的时序规避，属于 workaround。
- 隐藏上屏预览层**不能用** `wl_surface_attach(NULL)`：Weston 14 会把这块“无缓冲的全屏层”当成遮挡物，此后 DSI-1 不再合成 mpv 的 dmabuf 视频层，表现为整屏纯黑（连杀应用都不恢复）。现在贴一块 alpha=0 的全尺寸 shm 缓冲，见 `src/wlview.cpp` 的 `setVisible()`。
- 点播必须等 `firstFrame` 再隐藏上屏：mpv 从窗口起播、首帧到达前的窗口是纯黑，提前隐藏会让用户看到黑屏（网络慢时可能黑十几秒）。等待期间保持“正在加载视频…”的预览页，见 `src/app.cpp` 的 `videoOnTop`。
- 直播走 `rkmpp-copy`，比点播的零拷贝更吃 CPU；下屏两栏弹幕仍有约 15 帧/秒的丢帧。
- 直播弹幕依赖 WebSocket；部分网络会阻断 `broadcastlv` 的 Upgrade，弹幕显示连接失败，视频不受影响。
- 投币被 B 站 geetest4 风控拦截；本项目只做本机“伪投币”，一键三连中的点赞/收藏是真实的。
- UP 主主页、稍后再看、追番、离线下载、多收藏夹选择尚未接入；搜索/评论只取首屏或第一页。
- 视频字幕（B 站 CC）未接入；目前只有弹幕 ASS。
- 触摸/手柄全路径仍需要更多真机回归（休眠唤醒、前端抢占输入、不同固件版本）。

## 未解决的问题

1. **直播丢帧**：目前约 15 帧/秒，已通过两栏批量刷新、跳过上屏重绘、降低进程优先级缓解，尚未压到 0。
2. **直播零拷贝**：FLV+AVC 在 dmabuf 路径下解码器输出软件帧，`hwupload` 失败；暂时只能用 copy。
3. **4K 落屏时序**：Weston 在输出枚举完成前会把全屏窗口放到默认下屏；当前用“窗口 + file-loaded 后指定 DSI-1”规避，未从 Weston 层修复。
4. **缓存 LRU 精度**：`cache/covers` 按 mtime 清理，长时间只读浏览时可能淘汰仍常用的封面。
5. **WebSocket 网络阻断**：掌机到 `broadcastlv` 的 443 Upgrade 被中间网络黑洞，只能走 2244 明文；换网络可能失效。
6. **完整输入回归**：尚未覆盖所有固件/前端组合下的按键、触摸与退出路径。
7. **Weston 截图协议崩溃**：Weston 14.0.2 的 `weston_capture_v1` 会触发 `libweston/output-capture.c:193` 断言（`weston-screenshooter` 一跑必崩），合成器 abort 后整屏冻结成黑，只能重启 weston。本应用不调用该协议；若前端/截图服务调用需注意。

---

## 项目结构

```text
bili-rg-ds-plus/
├── assets/
│   ├── emoji/            # Twemoji 72×72 PNG（CC-BY 4.0）
│   ├── fonts/            # 文泉驿微米黑
│   ├── icons/            # 点赞/投币/收藏/番剧头像等
│   ├── pinyin.dat        # 离线拼音词表
│   └── icon*.png/svg     # 应用图标（300×300 供前端菜单）
├── docs/screenshots/     # README 用上下屏截图（1024×1536）
├── src/
│   ├── app.cpp/.h        # 页面、布局、焦点、输入、绘制
│   ├── data.cpp/.h       # 首页/搜索/详情/评论/动态/番剧/收藏
│   ├── bili_api.cpp/.h   # 登录、wbi 签名、视频详情等底层接口
│   ├── playurl.cpp/.h    # DASH/PGC 取流、编码与清晰度选择
│   ├── video.cpp/.h      # mpv 子进程 + IPC + 上屏定位
│   ├── live.cpp/.h       # 直播流与 WebSocket 弹幕
│   ├── danmaku.cpp/.h    # XML → ASS
│   ├── platform.cpp/.h   # SDL/evdev/触摸/双 surface
│   ├── wlview.cpp/.h     # wl_shm 顶层窗口
│   ├── ui.cpp/.h         # 画布、文本、圆角、emoji
│   ├── ui_kit.cpp/.h     # 图标与控件
│   ├── ime.cpp/.h        # 拼音输入法
│   ├── core.cpp/.h       # 日志、路径、JSON、HTTP、任务线程
│   ├── http.cpp/.h       # TLS HTTP
│   └── third_party/      # stb_image、qrcodegen
├── BiliRGDSPlus.sh       # 设备启动脚本
├── Makefile
├── package.sh
├── vendor/README.md      # 说明 mpv 运行时放哪里（仓库不包含）
├── LICENSE
└── THIRD_PARTY_NOTICES.md
```

---

## 构建

### 依赖

- Linux aarch64 工具链（或在 aarch64 容器/设备上原生编译）。
- SDL2、SDL2_ttf、FreeType、OpenSSL、wayland-client/cursor/egl、xkbcommon、zlib、pthread。
- 一个 `third_party/prefix` 前缀目录（头文件 + 静态/动态库）。本仓库**不包含**该前缀，可用作者此前的 bili_music 构建脚本或自行交叉编译。

`Makefile` 默认：

```make
PREFIX ?= ../third_party/prefix
CXX    ?= g++
CC     ?= gcc
```

交叉编译示例：

```sh
make static -j4 \
  CXX=aarch64-linux-gnu-g++ \
  CC=aarch64-linux-gnu-gcc \
  PREFIX=/path/to/prefix
```

在 aarch64 容器中（作者开发环境）：

```sh
docker exec pkbuild bash -lc 'cd /rsd/bili-rg-ds-plus && make static -j4'
```

产物：`build/bili-rg-ds-plus-static`

### mpv 运行时

播放依赖 `vendor/mpv/bin/mpv` 及其 `lib/`。仓库不包含二进制，请放入一个带 rkmpp 的 mpv 0.41 + FFmpeg 6.1 前缀：

```text
vendor/mpv/
├── bin/mpv
└── lib/...
```

要求 Wayland/GLES 构建，支持 `--vo=dmabuf-wayland --hwdec=rkmpp` 和 `--vo=gpu --hwdec=rkmpp-copy`。

### 打包

```sh
./package.sh
```

生成：

```text
dist/Roms/APPS/BiliRGDSPlus/
dist/Roms/APPS/BiliRGDSPlus.sh
dist/Roms/APPS/Imgs/BiliRGDSPlus.png
```

---

## 部署与运行

```sh
mount -o remount,rw /mnt/mmc
cp -r dist/Roms/APPS/BiliRGDSPlus /mnt/mmc/Roms/APPS/
cp dist/Roms/APPS/BiliRGDSPlus.sh /mnt/mmc/Roms/APPS/
mkdir -p /mnt/mmc/Roms/APPS/Imgs
cp dist/Roms/APPS/Imgs/BiliRGDSPlus.png /mnt/mmc/Roms/APPS/Imgs/
```

从掌机前端菜单启动 `BiliRGDSPlus`。启动脚本会：

- 把 `.new` 原子替换为当前二进制；
- `mount -o remount,rw /mnt/mmc`（只读 vfat 时）；
- 清除 `/sys/class/anbernic_misc/tpctrl`，恢复触摸；
- 设置 `SDL_VIDEODRIVER=offscreen`、`XDG_RUNTIME_DIR`、`WAYLAND_DISPLAY`。

> 调试时不要用 SSH 直接拉起交互实例：前端仍可能持有手柄/电源键，导致按键操作到菜单。
> 需要出图请用 `SDL_VIDEODRIVER=dummy` 的 `--shot`；真机交互从掌机菜单进入。

### 直接运行（调试）

```sh
cd /mnt/mmc/Roms/APPS/BiliRGDSPlus
BILIRGDS_ROOT=$PWD BILIRGDS_DATA=$PWD/data BILIRGDS_CACHE=$PWD/cache \
  SDL_VIDEODRIVER=offscreen XDG_RUNTIME_DIR=/var/run WAYLAND_DISPLAY=wayland-0 \
  ./bili-rg-ds-plus
```

### 无头截图

```sh
SDL_VIDEODRIVER=dummy BILIRGDS_ROOT=$PWD ./build/bili-rg-ds-plus-static \
  --shot build/home.bmp --page home --wait 5
```

`--page`：`home / search / history / favorites / settings / dynamic / player`。另有 `--query`、`--tab 0..5`、`--bvid`、`--season`、`--live`、`--stab 0..3`、`--ptab 0..3` 等调试参数。

---

## 数据与隐私

- 登录态只在设备本地 `data/session.ini`，**不会提交到仓库**；`.gitignore` 已排除 `data/`、`cache/`、`build/`、`dist/`。
- 弹幕 `.ass` 在停止播放/离开播放页时删除，启动时再清遗留，下次播放重新生成。
- 封面缓存 `cache/covers` 启动时按 mtime 近似 LRU 限制到约 1800 张 / 120MB。
- 历史、收藏、关注等数据来自 B 站账号；本项目不收集、不上传任何用户数据。完整说明见 [PRIVACY.md](PRIVACY.md)。

---

## 致谢

- [0sour/bili-duo](https://github.com/0sour/bili-duo)：双屏形态、布局与设计系统的参考。
- [wiliwili](https://github.com/xfangfang/wiliwili)：B 站客户端功能与接口行为的参考。
- [mpv](https://mpv.io/)、[FFmpeg](https://ffmpeg.org/)、[ffmpeg-rockchip](https://github.com/nyanmisaka/ffmpeg-rockchip)、[Rockchip MPP](https://github.com/rockchip-linux/mpp)、[libplacebo](https://github.com/haasn/libplacebo)：播放与硬解。
- [Twemoji](https://github.com/jdecked/twemoji)：emoji 图形（CC-BY 4.0）。
- [SDL](https://www.libsdl.org/)、[FreeType](https://freetype.org/)、[OpenSSL](https://www.openssl.org/)、[Wayland](https://wayland.freedesktop.org/)、[xkbcommon](https://xkbcommon.org/)。
- [Project Nayuki qrcodegen](https://www.nayuki.io/page/qr-code-generator-library)、[stb](https://github.com/nothings/stb)。
- 文泉驿微米黑字体作者与贡献者。
- 以及所有在 RG DS Plus 上折腾双屏、Weston 和 rkmpp 的社区资料。

第三方资源的完整许可、复用模块与商标说明见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

## License

源代码以 [MIT](LICENSE) 发布；Twemoji、字体、B 站图标、截图与运行时依赖遵循各自许可证，详见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

本项目是非官方客户端，与哔哩哔哩无隶属关系；请同时阅读 [PRIVACY.md](PRIVACY.md)。
