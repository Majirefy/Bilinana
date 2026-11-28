# 隐私声明 / Privacy Policy

最后更新：2026-11-28

BiliRGDSPlus 是**非官方**的 B 站第三方客户端，运行在 Anbernic RG DS Plus 掌机上。
本项目没有作者运营的服务器，不收集、不上传任何用户数据，也不包含统计、广告、崩溃上报或远程配置 SDK。

## 1. 本地保存的数据

应用只在设备本地保存运行所需的数据：

| 数据 | 位置 | 用途 | 保留 |
| --- | --- | --- | --- |
| 登录 Cookie（`SESSDATA`、`bili_jct`、`buvid3/4`、`DedeUserID` 等） | `data/session.ini` | 以你的账号访问 B 站接口（历史、收藏、1080P+、弹幕） | 直到你在应用内退出登录或删除该文件 |
| 偏好设置 | `data/volume.ini`、`quality.ini`、`live.ini`、`danmaku.ini`、`stats.ini` | 音量、默认清晰度、直播清晰度、弹幕区域、性能角标 | 直到删除文件 |
| 封面 / 头像 / 动态大图 | `cache/covers/` | 减少重复下载 | 启动时按 mtime 限量（1800 张 / 120MB） |
| 弹幕 ASS | `cache/danmaku/` | 交给 mpv 渲染 | 停止/离开播放页即删；启动清遗留 |
| 运行日志 | `data/bili-rg-ds-plus.log` | 本地排障 | 由你手动删除或卸载应用 |
| 应用配置 | `BILIRGDS_ROOT/data/` | 启动参数和状态 | 随应用目录 |

`data/session.ini` 权限为 `0600`（仅当前用户可读写）。仓库的 `.gitignore` 已排除 `data/`、`cache/`、`build/`、`dist/` 与 `vendor/mpv/`，不要把登录态提交到 Git。

## 2. 网络请求

应用直接连接 B 站官方域名，不经过作者服务器：

- `api.bilibili.com`：视频、用户、历史、收藏、关系、评论、搜索、播放地址
- `api.live.bilibili.com` / `broadcastlv.chat.bilibili.com`：直播间信息、清晰度、实时弹幕 WebSocket
- `passport.bilibili.com`：扫码登录
- `comment.bilibili.com`：弹幕 XML
- `i0.hdslb.com` 等 B 站图片 CDN：封面、头像、表情
- B 站视频/直播 CDN：实际音视频流

这些请求会携带你的 B 站 Cookie、设备网络 IP 和常见 HTTP 头，用于鉴权与播放。B 站如何收集和处理这些数据，适用[哔哩哔哩隐私政策](https://www.bilibili.com/blackboard/privacy-pc.html)。

应用没有自建代理、没有中转服务器，也不把 Cookie 或观看记录发送给作者或第三方。

## 3. 设备权限

应用使用：

- 网络访问（B 站接口与 CDN）
- 读取 `/dev/input/event*`：手柄、机身按键、触摸；不会 grab 触摸设备
- `/dev/dri/*`、`/dev/mpp_service`、`/dev/rga`：屏幕输出与硬件解码
- 本地文件读写：仅应用目录下的 `data/`、`cache/`、`assets/`

不读取通讯录、短信、相册、麦克风或摄像头；不申请 Android 权限（本项目不是 Android 应用）。

## 4. 数据共享与第三方

- 不向作者或任何第三方出售、共享、上传用户数据。
- 音视频、评论、弹幕等内容由 B 站提供；Twemoji 等静态资源随应用本地分发。
- 应用内嵌的 mpv/FFmpeg 只在本机运行，不联网上报。
- 项目没有广告、统计埋点、崩溃收集或自动更新检查。

## 5. 数据删除

- 退出登录：应用内退出，或删除 `data/session.ini`。
- 清空封面/弹幕缓存：设置页“封面缓存”行按 A，或删除 `cache/covers/`、`cache/danmaku/`。
- 清空全部本地数据：删除应用目录下的 `data/`、`cache/`。
- 卸载应用：删除 `/mnt/mmc/Roms/APPS/BiliRGDSPlus/` 即删除全部本地数据。

请注意：B 站服务器上的账号数据（历史、收藏、关注、评论等）由 B 站保存，删除本地文件不会删除这些服务器数据；需在 B 站账号内操作。

## 6. 安全说明

- 登录 Cookie 等同于账号凭据，请勿把 `data/session.ini` 发给他人或提交到 Git。
- 日志可能包含视频 BV 号、直播间号、播放地址（含签名参数）和错误信息；排障后建议删除。
- 本项目按“现状”提供，不承诺修复所有安全问题；发现漏洞请通过 GitHub Issues 私下说明，不要公开 Cookie。

## 7. 儿童隐私

应用不面向儿童单独收集数据；未登录也可浏览公开内容。登录与账号相关操作由用户自行决定。

## 8. 变更

隐私策略如有变更，会在仓库的 `PRIVACY.md` 更新并注明日期。继续使用即表示接受更新后的说明。

## 9. 联系

通过项目 GitHub Issues 联系；请勿在 Issue 中粘贴 `SESSDATA`、`bili_jct`、完整 Cookie 或带签名的播放地址。

---

## English summary

BiliRGDSPlus is an unofficial Bilibili client. It has no author-operated server, no analytics, and no telemetry. Login cookies are stored only in `data/session.ini` (mode 0600) and are sent only to Bilibili domains. Covers and danmaku are cached locally and pruned as described above. You can delete all local data by removing the app's `data/` and `cache/` directories. Bilibili's own privacy policy applies to data processed by Bilibili.
