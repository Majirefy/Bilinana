# Changelog

## 1.1.5 — 2026-12-12

- Fix crashes when scrolling long feeds. Home, search, history and favourites used to
  render the whole list into one off-screen texture (about 100 rows / 26712 px at 300
  cards, ~90 MB per copy); that exceeded Mali's 4096 px texture limit and the extra
  copies in the GLES composite path pushed the process into OOM. Cards are now rendered
  into a fixed-height window (1347 px) that follows the scroll offset, so memory stays
  flat no matter how far the feed is scrolled (300 / 1000 / 2000 cards all peak around
  52 MB RSS).
- The grid cache key only covers the visible window instead of the whole list, so
  scrolling no longer rebuilds the strip or re-decodes hundreds of cards.
- `readTextureLayer()` now rejects layers over 4096 px or 24 MB and falls back to the
  software path instead of allocating them.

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
