# Bilinana on BananaOS

Bilinana 1.1.7 is a native dual-screen Bilibili client for **BananaOS 0.6.0 / RG DS Plus and RG DS**.
The Store package is in [`store/`](store/README.md); this file documents the platform build
and runtime contract.

## Platform shape

BananaOS's menu owns DRM/KMS and releases it when a Port/Store app starts. Bilinana takes
over both DSI panels directly:

- `src/banana_drm.{h,cpp}` finds the two panels, creates DRM dumb buffers for the UI and an
  EGL/GBM surface for video, then page-flips each panel.
- Top panel: EGL/GBM + libmpv's OpenGL ES render API.
- Bottom panel: a 1024×1536 software canvas feeds cached RGBA layers; a dedicated EGL/GBM
  surface composites top/cards/chrome/comment/progress layers on the GPU. If layers are
  unavailable it falls back to the original dumb-buffer software path.
- `src/platform.cpp` uses the `BANANA` backend, `retrogame_joypad` evdev mapping, shared
  touch reading and `BILIRGDS_NO_PANELS=1` for headless screenshots.

There is no Wayland compositor in the app path on BananaOS. Do not build the upstream
`wlview.cpp`/xdg-shell sources for the Banana target.

## Build sources

`-DBANANA` build, without `wlview.cpp` and `xdg-shell-protocol.c`:

```text
core.cpp http.cpp platform.cpp banana_drm.cpp ui.cpp ui_kit.cpp mock.cpp app.cpp
danmaku.cpp main.cpp bili_api.cpp qrcodegen.cpp data.cpp playurl.cpp video.cpp
volume.cpp ime.cpp quality.cpp live.cpp gles_layer.cpp
```

Tested toolchain: Zig 0.17.1, target `aarch64-linux-gnu.2.41`, glibc 2.41. Headers:
SDL2, SDL2_ttf, OpenSSL, zlib, FreeType, Mesa/EGL/GLES, libdrm, libmpv headers.

Example object build:

```sh
zig c++ -target aarch64-linux-gnu.2.41 -O1 -g -std=c++17 -DBANANA -D_REENTRANT \
  -Isrc -Isrc/third_party \
  -I<SDL2>/include -I<SDL2_ttf> -I<openssl>/include -I<zlib> \
  -I<mesa>/include -I<libdrm>/include/libdrm -I<mpv>/include \
  -c src/app.cpp -o build/obj/app.o
```

Link:

```sh
zig c++ -target aarch64-linux-gnu.2.41 -o build/bili-rg-ds-plus-banana build/obj/*.o \
  -L<device libs> -lmpv -lSDL2_ttf -lSDL2 -lfreetype -lssl -lcrypto -lz \
  -lEGL -lGLESv2 -lgbm -ldrm -lm -ldl -lpthread \
  -Wl,-rpath,'$ORIGIN/../lib/mpv' -Wl,-rpath,/usr/lib -no-pie
```

If `app.h`, `platform.h`, `ui.h` or another struct header changes, **rebuild every source
file**. Partial rebuilds with a different `App`/`InputState` layout corrupt memory and show
up as `std::overflow_error: __next_prime overflow` after home loads.

## Runtime bundle

The Store/Port package is self-contained:

```text
Bilinana/
  bin/bilinana
  launch.sh
  VERSION
  fonts.conf
  assets/       # icons, fonts, emoji, CA bundle
  lib/mpv/      # libmpv + FFmpeg
  lib/ass/      # libass, fontconfig, fribidi, harfbuzz...
  lib/stubs/    # libpulse/libxkbcommon/libwayland-cursor etc. stubs
  data/ cache/  # kept across updates
```

`store/launch.sh` sets `BILIRGDS_ROOT`, `BILIRGDS_DATA`, `BILIRGDS_CACHE`,
`BILIRGDS_SOFT_DECODE=1`, `BILIRGDS_GLES_COMPOSITE=1`,
`BILIRGDS_GLES_SKIP_SOFTWARE=1`, `FONTCONFIG_FILE` and `LD_LIBRARY_PATH` relative to its
own directory. The GPU flags are the 1.1 default; the software path remains available if
EGL/layers fail. `fonts.conf` uses `assets/fonts` and `cache/fontconfig`, so the app works
from any install path.

## Hardware decoding

Stock BananaOS 0.6.0 has `CONFIG_MEDIA_SUPPORT=n`; there is no `/dev/video*`,
`/dev/mpp_service` or bound rkvdec/hantro driver. Verified on the device:

- `v4l2request` is unsupported by the bundled libmpv build and has no V4L2 device;
- `rkmpp` fails with `Could not create device`;
- `hwdec=auto` falls back to software decoding.

Bilinana therefore uses `hwdec=no` and prefers AVC for CPU decoding. 720p AVC is the
recommended mode. Hardware decode requires a custom kernel with V4L2/VDEC (or MPP), a
rebuilt libmpv and app changes.

## Verified

- BananaOS 0.6.0, kernel `7.2.7-banana`, RG DS Plus, dual 1024×768 panels.
- RG DS (dual 640×480 panels): panel sizes are read from DRM/KMS and the 1024×768 logical layers are scaled on present; not yet verified on RG DS hardware.
- Playback, DASH audio, ASS danmaku, touch lists/comments, volume keys and menu return
  confirmed on hardware.
- UI scroll frame ~25–30 ms with top preview/app bar/card-strip caches; software UI.
- Store package extracted and launched from its own directory on the device.
