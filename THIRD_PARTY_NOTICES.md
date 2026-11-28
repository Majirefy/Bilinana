# 第三方组件与版权说明

本项目源代码以 **MIT License** 发布，完整文本见 [`LICENSE`](LICENSE)。
`assets/`、`docs/screenshots/` 和运行时依赖有不同的版权/许可，列表如下。

## 1. 本项目代码与复用

- `src/` 下的原创代码：Copyright (c) 2026 BiliRGDSPlus contributors，MIT。
- 部分基础设施（`core`、`http`、`platform`、`wlview`、`ui`、`ui_kit`、`ime`、拼音词表）来自作者此前的 **bili_music** 项目，由同一作者以 MIT 随本项目发布；如你并非该部分版权所有者，请在再分发前自行确认权利。
- `src/third_party/stb_image.h`：Sean Barrett 及贡献者，Public Domain / MIT。
- `src/third_party/qrcodegen.hpp`、`src/qrcodegen.cpp`：Project Nayuki，MIT。

## 2. 设计与接口参考（未复制代码）

- **[0sour/bili-duo](https://github.com/0sour/bili-duo)**（MIT）：双屏布局、设计系统、焦点与播放控制台的交互参考。本项目是独立的 C++/Wayland 实现，未复制其 Kotlin/Compose 源码。
- **[xfangfang/wiliwili](https://github.com/xfangfang/wiliwili)**（GPLv3）：B 站客户端功能、接口行为与 mpv 使用方式的参考。本项目未复制其源代码；如后续引入其代码，该部分必须按 GPLv3 分发。

## 3. 运行时资源

### Twemoji
- 图形来源：[jdecked/twemoji](https://github.com/jdecked/twemoji)
- 版权：© Twitter, Inc. and other contributors
- 许可：**CC-BY 4.0**，https://creativecommons.org/licenses/by/4.0/
- 使用方式：仅选取 72×72 PNG 子集，未修改图形；用于渲染标题、评论、简介中的 Unicode emoji。
- 详细说明：[`assets/emoji/README.md`](assets/emoji/README.md)

### 文泉驿微米黑
- 文件：`assets/fonts/wqy-microhei.ttc`
- 版权：文泉驿项目及贡献者
- 许可：**Apache License 2.0**，https://www.apache.org/licenses/LICENSE-2.0
- 使用方式：未修改字体文件，用于界面中文显示。
- 说明：[`assets/fonts/README.md`](assets/fonts/README.md)

### 应用图标
- `assets/icon.svg`、`icon-*.png`：本项目原创，MIT。
- `assets/icons/like.png`、`coin.png`、`fav.png`：按用户提供的 SVG 渲染，随本项目 MIT 发布（如 SVG 本身来自第三方，请补充其许可）。
- `assets/icons/pgc_avatar.png`：用户提供的哔哩哔哩电视图标，仅用于标识番剧/影视内容；**不在 MIT 授权范围内**，哔哩哔哩名称与图标归哔哩哔哩所有。再分发前请确认你有权使用。
- `assets/icons/star.png`：本项目生成的收藏导航图标，MIT。

### 拼音词表
- `assets/pinyin.dat`：由作者此前项目整理，随本项目 MIT 发布。

## 4. 截图中的内容

`docs/screenshots/` 中的封面、头像、视频标题、评论、弹幕等来自哔哩哔哩及其用户，版权归原作者/哔哩哔哩所有；截图仅用于展示本软件界面，不构成对这些内容的再授权。

## 5. 运行时依赖（不随本仓库分发）

以下组件由使用者自行安装/放入 `vendor/mpv/`，遵循各自许可证：

| 组件 | 许可 | 说明 |
| --- | --- | --- |
| mpv | GPLv2+ | `vendor/mpv/`，本仓库不包含二进制 |
| FFmpeg / ffmpeg-rockchip | LGPL-2.1+ / GPL | 编入 mpv，随 mpv 分发时遵循其许可 |
| Rockchip MPP | Apache-2.0（以上游为准） | 硬件解码 |
| libplacebo | LGPL-2.1+ | 渲染 |
| SDL2 / SDL2_ttf | zlib | 窗口、字体 |
| FreeType | FTL / GPLv2 | 字体渲染 |
| OpenSSL | Apache-2.0 | TLS/HTTP |
| Wayland / wayland-protocols | MIT | 窗口系统 |
| xkbcommon | MIT | 键盘 |
| zlib | zlib | 弹幕解压 |
| libdrm | MIT | DRM |
| libass | ISC | 字幕（mpv 使用） |

## 6. 商标声明

BiliRGDSPlus 是**非官方**项目，与哔哩哔哩（Bilibili）无隶属或背书关系。“哔哩哔哩”“Bilibili”“B站”及相关图标是哔哩哔哩的商标或注册商标。本项目仅以描述性方式提及 B 站，不声称获得官方授权。

## 7. 免责声明

本项目按“现状”提供，不提供任何明示或暗示担保。使用第三方客户端可能违反 B 站用户协议，并存在账号风控风险；请自行评估。因使用本软件造成的账号、数据或设备损失，作者不承担责任。
