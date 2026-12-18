# Changelog

## 1.1.7 — 2026-12-18

- RG DS support: panel resolution is read from the active DRM/KMS mode instead
  of assuming 1024×768. On RG DS (640×480 panels) the 1024×768 logical layout
  is scaled down for both GLES and software presentation, and touch input is
  mapped back from the panel's raw axis range to the logical coordinates.
  RG DS Plus keeps its native 1:1 layout.
- Player progress bar drag: press and drag the progress bar to scrub with a
  live preview (time label and knob follow the finger), release to seek mpv
  to that position. Playback position updates pause while dragging.
- Fixed the GPU player progress overlay being drawn in 1024×1536 canvas
  coordinates inside a 1024×768 texture (so it was clipped and invisible on
  the comments tab). It now uses panel-local coordinates and refreshes per
  drag event while scrubbing.
- RG DS adaptation is not yet verified on RG DS hardware; progress drag was
  verified on RG DS Plus (forward and backward drags, preview held during
  drag, mpv seek on release).

## 1.1.6 — 2026-12-12

- Home, Search, History and Favorites now share one visible-row window cache
  (`gridStripTexture`); the GPU layer height is the viewport, not the entire
  accumulated list.
- Kept the 600 Home / 900 Search hard caps, hash dedup, and stop-on-failed-page
  behavior from 1.1.5.
- GLES layer creation now rejects strips over 4096 px or 24 MB and falls back
  to the software path instead of duplicating an oversized texture.
- Verified on device: 900 Search results with paging stopped at the cap, 477
  Home cards (API stopped at page 28), cards layer 884x1347, RSS ~140 MB, no
  crash.

## 1.1.5 — 2026-12-12

- Fixed an OOM crash after repeatedly refreshing Home or loading many Search
  result pages. The cards strip is now a visible-row window instead of a
  texture as tall as the entire list, so memory stays flat while scrolling.
- Home/Search results and dedup keys are hard-capped (600 / 900); reaching the
  cap shows a short toast and stops automatic paging.
- A failed append page now stops that feed instead of retrying the same page
  every frame on a flaky network.
- Dedup is now hash-based instead of O(n²) when a page is appended.
- Verified on device: 477 Home cards and 900 Search results, RSS ~120 MB and
  bounded cards layer; the pre-fix build grew past 250 MB at 226 Home cards.

## 1.1.4 — 2026-12-09

- Settings/About now reads the installed `VERSION` file instead of a hardcoded 1.0.0 string.
- No other behavior changes.


## 1.1.3 — 2026-12-09

- Cache the Qmunana-style blurred cover by source texture; the top cache no longer
  re-blurs the same cover once per minute.
- No visual/behavior changes.


## 1.1.2 — 2026-12-09

- Top-screen cover background now uses Qmunana's frosted treatment: 256×192 render,
  box blur radius 9 with 3 passes, then scaled to the panel.
- Replaced the stacked flat dark overlays with Qmunana's 70→180 alpha scrim.
- Functional UI/path unchanged.


## 1.1.1 — 2026-12-09

- New pixel-art app icon: current TV design, wink face and the supplied bilibili wordmark.
- All icon sizes replaced with transparent PNGs (32/64/128/256/300/512).
- Icon source updated; no functional changes.

## 1.1.0 — 2026-12-05

GPU-composited UI and dual-screen polish on top of 1.0.0.

### Performance

- Added an EGL/GBM GLES compositor for the bottom panel.
- Cache top preview, cards, chrome, player comments and progress as RGBA layers;
  scrolling is a texture offset instead of a full software redraw.
- Batched the top/bottom DRM page flips.
- Home continuous scroll: ~56fps / 16.9ms (was ~30fps software).
- Player comment scroll: ~56fps; progress is a separate overlay.
- Full software fallback remains.

### Fixes and UX

- Fixed top-panel flicker when opening comments during playback.
- Fixed top preview corner bleed.
- Added touch scrolling/inertia for Dynamic feed/comments, parts and related lists.
- Parts/related are touch-only; removed ineffective SELECT hints/actions.
- Aligned parts/related/comment focus frames and inset comment timestamps.
- Settings B now leaves the page directly; page changes invalidate GPU layers.
- Toast/load-more are composited as an overlay instead of dropping back to software.

### Other

- Version/docs/Store catalog updated for 1.1.0.
- Store/Ports launcher enables the GPU UI path by default.

## 1.0.0 — 2026-12-05

First Store-ready BananaOS release: dual-screen DRM/KMS UI, libmpv playback, danmaku,
QR login, comments, history/favourites, live and Store packaging.
