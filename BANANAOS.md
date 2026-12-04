# BananaOS 移植（P1，实验）

这个分支把 BiliRGDSPlus 的**双屏 UI** 移植到 BananaOS 0.6.0（RG DS Plus）。视频还未接入：
`app.cpp` 的 `headlessVideo()` 检测到 `SDL_VIDEODRIVER=dummy` 会跳过 mpv，播放页显示演示模式。

## 改动

| 文件 | 改动 |
|---|---|
| `src/platform.h` | `BANANA` 构建下不包含/使用 `WlView` |
| `src/platform.cpp` | `SDL_VIDEODRIVER=dummy` + `SDL_BANANA_PANELS=stack`，1024×1536 窗口，`SDL_UpdateWindowSurface` 贴屏；`BILIRGDS_NO_PANELS=1` 纯无头；按 BananaOS 的 `retrogame_joypad` 重映射按键 |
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

- BananaOS 0.6.0 / kernel 7.2.7 / RG DS Plus，双 1024×768。
- 窗口创建 + 双屏贴图 30 s，退出后菜单 0.29 s 恢复。
- 输入：`retrogame_joypad`，键码 B/A/X/Y = 304/305/307/308（DTS 标签：BTN-B=SOUTH、BTN-A=EAST）、L1/R1 = 310/311、L2/R2 = 312/313、SELECT/START = 314/315、MODE=316；
  摇杆 `ABS_X/Y` −1800..1800；触摸 0..1023/0..767。
- 视频硬解不可用：BananaOS 内核 `CONFIG_MEDIA_SUPPORT=n`，无 V4L2/VDEC/MPP。

## 下一步

- P2：libmpv 软解 + 进程内软件/GLES 渲染（720p 现实）。
- 可选：自定义 BananaOS 内核打开 V4L2/VDEC 后走 `v4l2request` 硬解。
