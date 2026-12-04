# BananaOS 移植（P1，实验）

这个分支把 BiliRGDSPlus 移植到 BananaOS 0.6.0（RG DS Plus）：双屏 UI + 内嵌 libmpv 软解。
P2 已能播放（实测匿名 512×384 视频自动起播，`firstFrame=1`，菜单正常收回）；720p 用 GL→DRM
样片跑到 26.6 fps。音频用 DASH 独立音轨 `audio-add` 接入，音量走 BananaOS 的
`/usr/libexec/banana/volume`；弹幕 ASS 已接回：真 libass + fontconfig + WQY/DejaVu 字体（`sub-add`），少数特殊符号仍可能缺字。

## 改动

| 文件 | 改动 |
|---|---|
| `src/platform.h` | `BANANA` 构建下不包含/使用 `WlView` |
| `src/platform.cpp/.h` | 不再用 SDL 的 Banana 窗口：`BananaDrm` 自己拿 DRM master，上屏 EGL/GBM 视频、下屏 dumb buffer UI；`BILIRGDS_NO_PANELS=1` 纯无头；按 BananaOS 的 `retrogame_joypad` 重映射按键 |
| `src/banana_drm.{h,cpp}` | 双 DSI 的 CRTC/mode、dumb buffer、EGL/GBM、page flip、libmpv GL 上屏 |
| `src/video.cpp/.h` | 子进程 mpv/JSON IPC 改成内嵌 libmpv（CPU 软解 + OpenGL ES render API） |
| `src/bili_api.cpp` | 修一个 GCC 接受、Clang 报错的 UTF-8 多字节字符字面量 |

## 构建

需要 aarch64 Linux 的 SDL2 / SDL2_ttf / OpenSSL / zlib / FreeType。实测用 Zig 0.17.1 的
`aarch64-linux-gnu.2.41` 目标，链接 BananaOS 设备上的共享库（`-Wl,-rpath,/usr/lib`）：

```sh
zig c++ -target aarch64-linux-gnu.2.41 -O2 -std=c++17 -DBANANA -D_REENTRANT \
  -Isrc -Isrc/third_party \
  -I<SDL2>/include -I<SDL2_ttf> -I<openssl>/include -I<zlib> \
  -c src/<file>.cpp -o build/obj/<file>.o
```

源文件列表见 `Makefile`，但去掉 `wlview.cpp` 和 `xdg-shell-protocol.c`，并加 `-DBANANA`。
链接：

```sh
zig c++ -target aarch64-linux-gnu.2.41 -o build/bili-rg-ds-plus-banana build/obj/*.o \
  -L<device libs> -lSDL2_ttf -lSDL2 -lfreetype -lssl -lcrypto -lz -lm -ldl -lpthread \
  -Wl,-rpath,/usr/lib -no-pie
```

## 运行依赖

- `mpv/lib`：Bili 官方包里的 libmpv/FFmpeg（或自行编 0.41 + FFmpeg 6.1）。
- `ass-libs`：真 `libass.so.9`、fribidi、harfbuzz、unibreak、fontconfig、pcre2、graphite2；
  这样 mpv 能渲染 B 站弹幕 ASS。`libpulse`/`libxkbcommon`/`libwayland-cursor`/`libwayland-egl`
  用空桩，`libwayland-client` 用真库；`LD_LIBRARY_PATH=mpv/lib:ass-libs:stubs`。
- `fonts.conf` + `assets/fonts`（WQY + DejaVu）；`sub-font-provider=fontconfig`，
  `FONTCONFIG_FILE=/data/bili-test/fonts.conf`。
- 音频 `ao=alsa`；视频 `hwdec=no`（BananaOS 无 V4L2/VDEC）。

## 部署

```
/data/bili-test/prebuilt/
├── bili-rg-ds-plus-banana
├── assets/        # 上游 assets + ca.pem（系统 CA bundle）
├── data/ cache/
```

`assets/ca.pem` 必须有，否则 Bili 的静态 OpenSSL 找不到 CA，会先校验失败再降级。

Ports 入口：

```sh
#!/bin/sh
BL=$(cat /run/banana/panel-off 2>/dev/null)
[ -n "$BL" ] && echo 0 > "$BL/bl_power" 2>/dev/null && rm -f /run/banana/panel-off
cd /data/bili-test/prebuilt
export BILIRGDS_ROOT=$PWD BILIRGDS_DATA=$PWD/data BILIRGDS_CACHE=$PWD/cache
export SDL_BANANA_TOP=DSI-2
exec ./bili-rg-ds-plus-banana >> /data/bili-test/bili-banana.log 2>&1
```

新加的 Port 需要重启一次 `banana-ui` 才会进 library；也可以用
`printf '%s\n' /data/roms/ports/BiliBanana.sh > /run/banana/launch` 远程启动。

## 已验证

2026-12-04 用户实机确认：双屏播放、声音、弹幕、实体音量键同步均正常。

- BananaOS 0.6.0 / kernel 7.2.7 / RG DS Plus，双 1024×768。
- 窗口创建 + 双屏贴图 30 s，退出后菜单 0.29 s 恢复。
- 输入：`retrogame_joypad`，键码 B/A/X/Y = 304/305/307/308（DTS 标签：BTN-B=SOUTH、BTN-A=EAST）、L1/R1 = 310/311、L2/R2 = 312/313、SELECT/START = 314/315、MODE=316；
  摇杆 `ABS_X/Y` −1800..1800；触摸 0..1023/0..767。
- 视频硬解不可用：BananaOS 内核 `CONFIG_MEDIA_SUPPORT=n`，无 V4L2/VDEC/MPP。

## 下一步

- P2：libmpv 软解 + 进程内软件/GLES 渲染（720p 现实）。
- 可选：自定义 BananaOS 内核打开 V4L2/VDEC 后走 `v4l2request` 硬解。
