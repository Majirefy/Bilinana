# Bilinana

**Anbernic RG DS Plus 上基于 BananaOS 的原生双屏哔哩哔哩客户端。**

上屏放视频和视频信息，下屏放完整的触屏界面：首页、搜索、历史、收藏、播放控制、评论和设置。
它不是 Android 套壳，也不是把单窗口拉成两块屏，而是用 C++17 直接接管 BananaOS 的两块
DRM/KMS 屏幕。

- **当前正式版：** `1.1.5`
- **Release：** <https://github.com/Majirefy/Bilinana/releases/tag/v1.1.5>
- **Store 发布包：** [Bilinana-1.1.5-aarch64.zip](https://github.com/Majirefy/Bilinana/releases/download/v1.1.5/Bilinana-1.1.5-aarch64.zip)
- **分支与版本约定：** [store/README.md](store/README.md)
- **开发/移植笔记（给后续 Agent）：** [AGENTS.md](AGENTS.md)

![Bilinana 首页](docs/screenshots/v1-home.png)

## 1.1 的重点：在原项目基础上的优化

Bilinana 基于 **摸鱼王Pisce** 的原项目 **BiliRGDSPlus**，由 **Majirefy** 适配
BananaOS / RG DS Plus。1.1 主要不是加几个页面，而是把整条显示和交互链路重做了一遍。

### GPU 合成 UI：从约 30fps 到 56fps

原来的 UI 完全由 SDL 软件合成，RK3568 上滑动一帧约 25–30ms。1.1 增加了自己的
GLES 合成器：

- 下屏用独立的 **EGL/GBM surface**，不再只把软件画布 memcpy 到 DRM dumb buffer；
- 上屏预览、Home 卡片条、侧边栏/顶栏 chrome、评论列表和进度信息分别缓存成 RGBA 层；
- 每层只在内容、焦点、tab 或数据变化时重新烘焙；
- 纯滚动时只改 GL 纹理采样偏移，不再重画整页；
- 上下屏 page flip 合并提交，最后统一 drain DRM 事件。

实测 Home 连续滚动稳定在：

```text
56fps · 16.9ms/帧
render 5.7–6.3ms
present 10.4–11.0ms
```

在播放页评论区还进一步拆成了：

- 静态播放页 chrome；
- 可滚动的评论透明层；
- 每秒更新的进度/时间/统计 overlay。

这样播放评论时进度条会更新，但不会每秒重建整页。

### 双屏和视频路径

- 上屏视频继续走 libmpv + EGL/GBM，下屏 UI 走独立 GLES；
- 视频渲染前显式切回 top EGL context，修复了切评论时上屏闪烁；
- Player 页面不再把缓存预览层盖到视频上；
- 默认保留完整的软件 UI 回退路径。

### 触摸和列表交互

- 首页、搜索、历史、收藏支持手指拖动 + 惯性；
- 动态页左侧动态内容和右侧评论都支持拖动、点击和惯性；
- 分P / 推荐右栏支持拖动；
- 评论支持拖动、点头像/评论展开楼中楼、加载更多；
- 推荐和分P去掉了没有实际作用的 SELECT 高亮/提示，改为直接触摸选择。

### 原生播放与账号

- 内嵌 libmpv，DASH 音视频、libass 弹幕、字体配置和软解路径完整；
- 真实封面、渐变占位、顶部模糊背景、圆角裁切；
- 扫码登录、历史/收藏同步、直播弹幕、系统音量键轮询；
- 播放页清晰度/倍速/弹幕/音量设置，分P和推荐；
- 设置页、关于页、错误提示和加载态都做了统一样式。

### BananaOS 交付

- 双 DSI 面板 KMS、dumb buffer 和 page flip；
- Store 自包含包（二进制、assets、字体、CA、libmpv/ASS 运行库）；
- `data/`、`cache/` 跨更新保留；
- 同时保留手动 Ports 安装方式，便于调试。

## 功能

### 上屏

- 浏览时显示焦点视频的预览、标题、UP 主、播放量、简介和标签；
- 播放时用内嵌 libmpv 通过 OpenGL ES 直接渲染到上屏；
- 背景使用全屏模糊封面，前景封面保持清晰；
- 可显示 FPS、缓存速度、码率、丢帧等性能角标。

### 下屏

- **首页：** 推荐 / 热门 / 排行 / 番剧 / 影视 / 直播六个 tab；三列卡片、粉色焦点框、自动续页。
- **搜索：** 视频 / UP 主 / 番剧影视 / 直播四栏；离线拼音输入法、热门词和搜索历史。
- **历史 / 收藏：** 登录后加载账号列表；从播放页返回时保留焦点和滚动位置。
- **动态：** 动态内容和对应评论双栏，支持触摸滚动、选中和展开评论。
- **播放控制台：** 进度、播放/暂停、快退快进、清晰度、倍速、弹幕、音量、简介、
  评论、分P 和相关推荐。
- **评论：** 真实头像、等级、B 站表情、楼中楼展开/收起、翻页和**加载更多**。
- **设置：** 账号扫码登录、默认清晰度、直播清晰度、性能角标、弹幕、缓存和关于/致谢。
- **直播：** 上屏直播画面，下屏两栏实时弹幕。

## 架构

BananaOS 0.6.0 没有给应用使用的 Wayland/X 合成器，所以 Bilinana 自己接管 DRM/KMS：

```text
BananaOS 菜单 ──释放 DRM/输入──> Bilinana
                                  ├─ BananaDrm：双 DSI 屏幕、dumb buffer、page flip
                                  ├─ 上屏：EGL/GBM + libmpv OpenGL ES
                                  └─ 下屏：GLES 层合成 -> EGL/GBM -> DRM page flip
                                       └─ 软件 Canvas 作为内容来源 / 回退
```

- `src/banana_drm.*`：双屏 KMS、UI dumb buffer、EGL/GBM 上/下屏 surface、视频和 UI 的 page flip。
- `src/gles_layer.*`：把软件缓存导出为 RGBA 层。
- `src/platform.*`：`BANANA` 平台、evdev 输入、触摸拖动、GLES 层提交、无头截图。
- `src/video.*`：内嵌 libmpv、DASH 音视频、libass/fontconfig 弹幕 ASS。
- `src/app.*`、`src/ui.*`：页面、焦点/触摸、上屏预览、卡片条/评论层/进度 overlay。
- `src/playurl.*`：DASH 取流和软解优先 AVC 的选择逻辑。

### 性能路径

1. 下屏先按页面生成 raw RGBA 层（top / cards / chrome / comments / progress）；
2. `BananaDrm` 只在该层 version 变化时上传 GL 纹理；
3. 滚动由卡片/评论纹理的采样偏移完成；
4. 上下屏各自发 flip，最后统一等待 DRM 事件。

GPU UI 是 1.1 的默认路径；如果环境没有 EGL/GBM 或层未就绪，会自动回退软件绘制。

## 安装

### BananaOS Store

**不需要装到 Ports。** Store 包会安装到：

```text
/data/store/apps/bilinana/
/data/store/tiles/Bilinana.sh   # Store 自动创建
```

Store 包含二进制、assets、字体、CA 证书以及自带的 libmpv/ASS 运行库；
`data/` 和 `cache/` 会在更新时保留。

catalog 条目在 [`store/catalog-entry.json`](store/catalog-entry.json)，发布资产是
`Bilinana-1.1.5-aarch64.zip`。

目前还需要把 `catalog-entry.json` 合并进 BananaOS 的上游 catalog，Store 里才会出现
Bilinana 条目；提交分支已经准备好，见 `store/README.md`。

### 手动安装到 Ports（仅调试）

如果只想临时测试、不走 Store，也可以把 Release 解压到 `/data/roms/ports`：

```text
/data/roms/ports/Bilinana.sh
/data/roms/ports/Bilinana/
```

这只是调试入口，不是正式安装方式。重启一次 `banana-ui` 让新 Port 出现，或者远程启动：

```sh
printf '%s\n' /data/roms/ports/Bilinana.sh > /run/banana/launch
```

## 构建

目标平台是 aarch64 Linux，使用 BananaOS 的头文件和库。实测工具链是 Zig 0.17.1，
目标 `aarch64-linux-gnu.2.41`，编译时加 `-DBANANA`：

```sh
zig c++ -target aarch64-linux-gnu.2.41 -O2 -std=c++17 -DBANANA -D_REENTRANT \
  -Isrc -Isrc/third_party \
  -I<SDL2>/include -I<SDL2_ttf> -I<openssl>/include -I<zlib> \
  -I<mesa>/include -I<libdrm>/include/libdrm -I<mpv>/include \
  -c src/app.cpp -o build/obj/app.o
```

完整源文件列表见 [`BANANAOS.md`](BANANAOS.md)，链接时使用：

```sh
zig c++ -target aarch64-linux-gnu.2.41 -o build/bili-rg-ds-plus-banana build/obj/*.o \
  -L<device libs> -lmpv -lSDL2_ttf -lSDL2 -lfreetype -lssl -lcrypto -lz \
  -lEGL -lGLESv2 -lgbm -ldrm -lm -ldl -lpthread \
  -Wl,-rpath,'$ORIGIN/../lib/mpv' -Wl,-rpath,/usr/lib -no-pie
```

运行库由 [`store/package.sh`](store/package.sh) 打包，目录约定见
[`store/README.md`](store/README.md)。

## 键位

| 场景 | 操作 |
|---|---|
| 浏览 | 十字键/摇杆移动焦点；A 打开；B 返回；X 刷新；Y 搜索；L1/R1 切 tab；START 设置 |
| 播放 | 十字键操作左侧功能区；A 播放/暂停；B 返回；X 弹幕；L1/R1 右栏；SELECT 评论/简介操作；L2/R2 楼中楼翻页 |
| 评论 | 手指拖动滚动；点评论展开；点底部按钮加载更多 |
| 设置 | 上下选择；A 修改；B 直接退出设置；START 连按两次退出 |

分P和推荐列表没有键盘光标高亮，直接触摸滑动和点击选择。

## 已知限制

- 只在 **RG DS Plus / BananaOS 0.6.0** 上完整验证；其他 BananaOS 掌机/固件未做回归。
- 当前内核没有硬件视频解码，1080p/4K CPU 软解可能卡顿；720p AVC 最稳。
- 播放中视频路径仍是主要瓶颈：评论层可以 56fps，但视频解码/呈现时整体帧率会下降。
- UI GPU 合成稳定在 56fps 左右，距离严格 60fps 还有少量 vblank/调度抖动。
- B 站接口是非公开 Web API，可能遇到风控、限流或地区限制。
- Store catalog 发布需要在 BananaOS 上游合并 `catalog-entry.json`。

## 致谢与许可

Bilinana 基于 **摸鱼王Pisce** 的原项目 **BiliRGDSPlus**
（<https://github.com/pisce188/Bili-RG-DS-Plus>），由 **Majirefy** 适配 BananaOS。

感谢 **知喵~** 的底层支持和 **Augix频道** 的频道支持。设置里的“关于”页面保留了四位作者的
B 站关注按钮。

项目许可证见 [`LICENSE`](LICENSE)，第三方组件说明见
[`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)。
