# Bilinana

**Anbernic RG DS Plus 上基于 BananaOS 的原生双屏哔哩哔哩客户端。**

上屏放视频和视频信息，下屏放完整的触屏界面：首页、搜索、历史、收藏、播放控制和评论。
它不是 Android 套壳，也不是把单窗口拉成两块屏，而是用 C++17 直接接管 BananaOS 的两块
DRM/KMS 屏幕。

- **当前正式版：** `1.0.0`（2026-12-05 冻结）
- **Store 发布包：** [Bilinana-1.0.0-aarch64.zip](https://github.com/Majirefy/Bilinana/releases/download/v1.0.0/Bilinana-1.0.0-aarch64.zip)
- **Release：** <https://github.com/Majirefy/Bilinana/releases/tag/v1.0.0>
- **分支与版本约定：** [store/README.md](store/README.md)

![Bilinana 首页](docs/screenshots/v1-home.png)

## 功能

### 上屏

- 浏览时显示焦点视频的预览、标题、UP 主、播放量、简介和标签。
- 播放时用内嵌 **libmpv** 通过 OpenGL ES 直接渲染到上屏。
- 背景使用全屏模糊封面，前景封面保持清晰。
- 可显示 FPS、缓存速度、码率、丢帧等性能角标。

### 下屏

- **首页：** 推荐 / 热门 / 排行 / 番剧 / 影视 / 直播六个 tab；三列卡片、粉色焦点框、自动续页。
- **搜索：** 视频 / UP 主 / 番剧影视 / 直播四栏；离线拼音输入法、热门词和搜索历史。
- **历史 / 收藏：** 登录后加载账号列表；从播放页返回时保留焦点和滚动位置。
- **播放控制台：** 进度、播放/暂停、快退快进、清晰度、倍速、弹幕、音量、简介、
  评论、分 P 和相关推荐。
- **评论：** 真实头像、等级、B 站表情、楼中楼展开/收起、翻页和**加载更多**；
  支持手指拖动浏览。
- **设置：** 账号扫码登录、默认清晰度、直播清晰度、性能角标、弹幕、缓存和关于/致谢。
- **直播：** 上屏直播画面，下屏两栏实时弹幕。

### 输入与触摸

- 适配 RG DS Plus 的 `retrogame_joypad` 按键和摇杆。
- 首页、搜索、历史、收藏的视频网格支持手指拖动和惯性滚动。
- 评论列表支持拖动；点评论展开楼中楼，点底部按钮加载更多。
- 实体音量键由 BananaOS 的 `bananad` 处理，应用会轮询系统音量并同步下屏音量条。

## 架构

BananaOS 0.6.0 没有给应用使用的 Wayland/X 合成器，所以 Bilinana 自己接管 DRM/KMS：

```text
BananaOS 菜单 ──释放 DRM/输入──> Bilinana
                                  ├─ BananaDrm：双 DSI 屏幕、dumb buffer、page flip
                                  ├─ 上屏：EGL/GBM + libmpv OpenGL ES 渲染
                                  └─ 下屏：SDL 软件画布 -> DRM dumb buffer
```

- `src/banana_drm.*`：双屏 KMS、dumb buffer UI、EGL/GBM 视频 surface。
- `src/platform.*`：`BANANA` 平台、evdev 输入、触摸起点/拖动状态、无头截图模式。
- `src/video.*`：内嵌 libmpv、DASH 音视频、libass/fontconfig 弹幕 ASS。
- `src/app.*`、`src/ui.*`：页面、焦点/触摸、上屏预览和卡片条缓存。
- `src/playurl.*`：DASH 取流和软解优先 AVC 的选择逻辑。

### 性能

UI 目前是**软件合成**。上屏预览、顶栏和首页卡片条已经缓存成纹理，滚动时只做纹理偏移和 blit。
在 RK3568 上，滑动一帧从大约 200ms 降到 **25–30ms（约 30fps）**。

如果以后需要 60fps UI，下一步是给 `Canvas` 做一套 GLES 后端，而不是继续堆 SDL 软件缓存。

### 视频解码

**当前 BananaOS 内核不支持硬件解码。** 内核 `CONFIG_MEDIA_SUPPORT=n`，没有 `/dev/video*`、
`/dev/mpp_service`，rkvdec 驱动也没有绑定。实测：

- `v4l2request` 不受当前 libmpv 构建支持，也没有 V4L2 设备；
- `rkmpp` 报 `Could not create device`；
- `hwdec=auto` 自动退回软件解码。

所以 Bilinana 使用 `hwdec=no`，同清晰度优先 AVC。**720p AVC 是推荐档位**，1080p/4K
在 CPU 软解下可能掉帧。要硬解需要自定义内核打开 V4L2/VDEC（或 MPP），再重编 libmpv。

## 安装

### BananaOS Store

**不需要装到 Ports。** Store 包会安装到：

```text
/data/store/apps/bilinana/
/data/store/tiles/Bilinana.sh   # Store 自动创建
```

Store 包含二进制、assets、字体、CA 证书以及自带的 libmpv/ASS 运行库；
`data/` 和 `cache/` 会在更新时保留。catalog 条目在
[`store/catalog-entry.json`](store/catalog-entry.json)，发布资产是上面的
`Bilinana-1.0.0-aarch64.zip`。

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
| 播放 | 十字键操作左侧功能区；A 播放/暂停；B 返回；X 弹幕；L1/R1 右栏；SELECT 确认；L2/R2 楼中楼翻页 |
| 评论 | 手指拖动滚动；点评论展开；点底部按钮加载更多 |
| 设置 | 上下选择；A 修改；START 连按两次退出 |

## 已知限制

- 只在 **RG DS Plus / BananaOS 0.6.0** 上完整验证；其他 BananaOS 掌机/固件未做回归。
- 当前内核没有硬件视频解码，1080p/4K CPU 软解可能卡顿。
- B 站接口是非公开 Web API，可能遇到风控、限流或地区限制。
- GitHub Release 和 Store catalog 发布是两个步骤；后者需要把
  `store/catalog-entry.json` 合并进 BananaOS Store catalog。
- UI 仍是软件合成；GLES UI 后端是下一阶段性能工作。

## 致谢与许可

Bilinana 基于 **摸鱼王Pisce** 的原项目 **BiliRGDSPlus**
（<https://github.com/pisce188/Bili-RG-DS-Plus>），由 **Majirefy** 适配 BananaOS。

感谢 **知喵~** 的底层支持和 **Augix频道** 的频道支持。设置里的“关于”页面保留了四位作者的
B 站关注按钮。

项目许可证见 [`LICENSE`](LICENSE)，第三方组件说明见
[`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)。
