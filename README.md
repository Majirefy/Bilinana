# Bilinana

**A native dual-screen Bilibili client for BananaOS on the Anbernic RG DS Plus.**

Bilinana puts video on the top screen and the whole touch interface on the bottom: feed,
search, history, favourites, playback controls and comments. It is a C++17 application
built directly for BananaOS's DRM/KMS panels, not an Android wrapper or a stretched
single-window app.

- **Current release:** `1.0.0` (frozen 2026-12-05)
- **Store asset:** [Bilinana-1.0.0-aarch64.zip](https://github.com/Majirefy/Bilinana/releases/download/v1.0.0/Bilinana-1.0.0-aarch64.zip)
- **Release:** <https://github.com/Majirefy/Bilinana/releases/tag/v1.0.0>
- **Store/version policy:** [store/README.md](store/README.md)

![Bilinana home](docs/screenshots/v1-home.png)

## What it does

### Top screen

- Preview of the focused video while browsing, with a frosted, full-bleed cover backdrop.
- Video playback through an embedded **libmpv** render context (OpenGL ES on the top
  panel).
- Video info: title, UP, stats, tags, description and A/B hints.
- Optional performance overlay (FPS, cache, bitrate, drops).

### Bottom screen

- **Home:** recommendations, popular, ranking, anime, movies and live tabs; three-column
  cards with a solid pink focus frame; infinite loading.
- **Search:** video / UP / anime-movie / live results, Chinese pinyin IME, hot words and
  history.
- **History / favourites:** account lists with focus and scroll restored when returning
  from playback.
- **Player console:** progress, play/pause, seek, quality, speed, danmaku, volume,
  description, comments, parts and related videos.
- **Comments:** real avatars, levels, emotes, nested replies, expand/collapse, paging and
  **load more**; touch scrolling with inertia.
- **Settings:** account/QR login, default qualities, stats overlay, danmaku, cache info,
  about and credits.
- **Live:** stream playback with a two-column danmaku view.

### Input and touch

- `retrogame_joypad` button and stick mapping for the RG DS Plus.
- Finger scrolling with inertia on the home/search/history/favourites grids.
- Touch comment list: drag to scroll, tap a comment to expand replies, tap “load more”.
- Physical volume keys are reflected by polling BananaOS's volume service.

## Architecture (BananaOS 0.6.0)

BananaOS has no Wayland/X compositor for apps. Bilinana owns DRM/KMS itself:

```text
BananaOS menu ──releases DRM/input──> Bilinana
                                      ├─ BananaDrm: dual DSI panels, dumb buffers, page flips
                                      ├─ Top: EGL/GBM + libmpv GLES render API (video)
                                      └─ Bottom: SDL software canvas -> DRM dumb buffer (UI)
```

- `src/banana_drm.*` — dual-panel KMS setup, dumb-buffer UI, EGL/GBM video surface.
- `src/platform.*` — `BANANA` platform, evdev input, touch start/drag state, headless mode.
- `src/video.*` — embedded libmpv, DASH audio/video, danmaku ASS via libass/fontconfig.
- `src/app.*`, `src/ui.*` — pages, focus/touch handling, cached top preview and card strip.
- `src/playurl.*` — DASH selection with AVC preference for CPU decoding.

### Performance notes

UI composition is currently **software rendered**; the top preview, app bar and home card
strip are cached as textures, and scrolling only blits/offsets them. On the RK3568 this
takes a scroll frame from roughly 200 ms down to roughly 25–30 ms (about 30 fps).
A GLES UI backend is the next major step if 60 fps UI is required.

### Video decoding

**Hardware decoding is not available on the current BananaOS kernel.** The kernel has
`CONFIG_MEDIA_SUPPORT=n`; there is no `/dev/video*`, `/dev/mpp_service` or bound rkvdec
driver. libmpv therefore runs with CPU decoding (`hwdec=no`), preferring AVC at the same
quality. 720p AVC is the recommended mode. A custom kernel with V4L2/VDEC (or MPP) and a
rebuilt libmpv would be required for hardware decoding.

## Install

### BananaOS Store

The Store package contains the binary, assets, fonts, CA bundle and its own libmpv/ASS
runtime libraries. `data/` and `cache/` are kept across updates.

The catalog entry is in [`store/catalog-entry.json`](store/catalog-entry.json); the release
asset is the `Bilinana-1.0.0-aarch64.zip` linked above.

### Manual Ports install

Unzip the release into `/data/roms/ports`:

```text
/data/roms/ports/Bilinana.sh
/data/roms/ports/Bilinana/
```

Then restart `banana-ui` once so the new Port appears, or launch it remotely:

```sh
printf '%s\n' /data/roms/ports/Bilinana.sh > /run/banana/launch
```

## Build

Build for aarch64 Linux with BananaOS headers/libraries. The tested toolchain is Zig
0.17.1 targeting `aarch64-linux-gnu.2.41`, with `-DBANANA`:

```sh
zig c++ -target aarch64-linux-gnu.2.41 -O2 -std=c++17 -DBANANA -D_REENTRANT \
  -Isrc -Isrc/third_party \
  -I<SDL2>/include -I<SDL2_ttf> -I<openssl>/include -I<zlib> \
  -c src/app.cpp -o build/obj/app.o
```

Compile all sources listed in [`BANANAOS.md`](BANANAOS.md), link with:

```sh
zig c++ -target aarch64-linux-gnu.2.41 -o build/bili-rg-ds-plus-banana build/obj/*.o \
  -L<device libs> -lmpv -lSDL2_ttf -lSDL2 -lfreetype -lssl -lcrypto -lz \
  -lEGL -lGLESv2 -lgbm -ldrm -lm -ldl -lpthread \
  -Wl,-rpath,'$ORIGIN/../lib/mpv' -Wl,-rpath,/usr/lib -no-pie
```

Runtime pieces are staged by [`store/package.sh`](store/package.sh); see
[`store/README.md`](store/README.md) for the self-contained layout.

## Controls

| Context | Input |
|---|---|
| Browse | D-pad/stick move focus; A open; B back; X refresh; Y search; L1/R1 tab; START settings |
| Player | D-pad left panel; A play/pause; B back; X danmaku; L1/R1 right tab; SELECT confirm; L2/R2 nested replies |
| Comments | Finger drag scroll; tap comment to expand; tap bottom button to load more |
| Settings | Up/down select; A change; START twice quit |

## Limitations

- Validated on **RG DS Plus / BananaOS 0.6.0**; other BananaOS handhelds/firmware are not
  regression-tested.
- No hardware video decode on the stock kernel; 1080p/4K CPU decoding can stutter.
- Bilibili APIs are unofficial and can be rate-limited or region-blocked.
- Store catalog publication is separate from the GitHub release; merge
  `store/catalog-entry.json` into the BananaOS Store catalog.
- UI is software-composited; the next performance step is a GLES UI backend.

## Credits and licence

Bilinana is based on the original **BiliRGDSPlus** project by **摸鱼王Pisce**
(<https://github.com/pisce188/Bili-RG-DS-Plus>), adapted for BananaOS by **Majirefy**.

Thanks to **知喵~** for底层支持 and **Augix频道** for频道支持. Store/about pages include
follow buttons for all four creators.

The project is distributed under the licence in [`LICENSE`](LICENSE). Third-party notices
are in [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
