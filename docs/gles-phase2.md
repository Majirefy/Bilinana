# GLES compositor — Phase 2 bottom GPU composition

Branch: `perf/gles-ui`.

## What works

The three Phase 1 layers are uploaded as GL textures and composed on the bottom panel:

- chrome (1024×768) full-screen;
- cards (884×1080) with a vertical texture-coordinate offset for scrolling;
- top panel still uses the existing software/cache path during this phase.

`BananaDrm::presentBottomGles()` owns a small GLES2 shader, two RGBA textures,
`eglSwapBuffers`, GBM front-buffer lock and DRM page flip. Textures are re-uploaded only
when the layer `version` changes.

`BILIRGDS_GLES_COMPOSITE=1` enables the path. A benchmark switch
`BILIRGDS_GLES_SKIP_SOFTWARE=1` skips the bottom software draw once the layers are valid.

## Verified

The GPU-composed bottom frame was read back with `BILIRGDS_GLES_DUMP=/data/bili-test/gles-gpu.ppm`
and inspected: chrome, cards, focus frame and scrolling texture are correct.

`docs/screenshots/gles-phase2.png` is that GL readback.

## Current timing (RG DS Plus)

```text
fps ~21
frame ~31ms
render ~16–20ms (includes bottom GL page flip)
present ~12.6ms (top software panel + its page flip)
```

So the GPU bottom is working, but two synchronous page flips and the software top panel
still cap the frame rate. The next optimisation is to batch the two DRM flips/events (or
move the top preview to GL) before expecting 60fps.

## Known gaps

- only the Home page is GPU-composed;
- the software skip is a benchmark path; focus/tab/data changes do not yet trigger a
  clean layer rebuild;
- overlays (toast/loading) are not in the GL layer yet;
- top preview still goes through the software canvas.

## Phase 2.1 — batched flips + top GL

- Page flips are issued for both panels without waiting, then `waitFlips()` drains both
  DRM events once. DRM event buffers are parsed by `drm_event.length`; counting by
  `sizeof(drm_event)` was wrong and caused 100ms waits.
- The top preview layer is also uploaded and drawn through the top EGL surface, so the
  software top blit is skipped in composite mode.
- `BILIRGDS_GLES_DEMO_SCROLL=1` continuously scrolls the GPU card texture for measurement.

Continuous-scroll benchmark on the RG DS Plus:

```text
fps 56.0
frame 16.9ms
render 5.6ms
present 11.0ms
scroll cycles 0..470
```

The remaining ~4fps is mostly the single vblank/page-flip cadence and occasional
scheduling; the CPU no longer redraws the bottom UI during scrolling.

Known gaps: only Home is composited; dynamic overlays and focus/tab changes still need
layer rebuilds; the top layer is captured from the software top cache when it changes.

## Phase 2.2 — Home layer invalidation

`homeCardsTexture()` is now a separate builder. In composite mode it runs every frame
outside the software-skip branch, so focus/tab/data/cover changes rebuild the cards layer
while pure scrolling still only changes the GL texture offset. Empty tabs clear the
layer instead of keeping a stale one. Chrome has its own key (tab/rail/zone/clock).

Continuous GPU scroll remains stable at:

```text
fps 56.0
frame 16.9ms
render 5.7ms
present 10.9ms
```

The first frames after a layer rebuild are slower (the CPU paints the strip once), which
is expected and outside the steady-state scroll path.

## Phase 2.3 — History and Favourites

The same card-strip layer is now used by History and Favourites:
`feedCardsTexture()` builds one strip for the active page, and the chrome layer captures
rail/app bar/mode bar for those pages. Home, History and Favourites share the bottom GPU
compositor; Search and the Settings/profile pages still use the software path.

Steady-state GPU scroll remains ~56fps / 16.9ms.

## Phase 2.4 — Search results

Search results now use their own card strip (`searchCardsTexture`) and a search chrome
layer (search box, result tabs and count). `BILIRGDS_GLES_COMPOSITE` covers:
Home, History, Favourites and Search results; Search only composites when a query has
returned a non-empty result list, and falls back to software while loading/error/keyboard
or empty.

On device the search layer built at 884×1881 and the first composite frame logged:

```text
bottom gles ... chrome=1024x768 cards=884x1881 scroll=0
top gles ... ok=1
```

The first layer-build frame is intentionally slow (CPU paints the strip once); subsequent
scroll frames use the GPU texture offset.

## Phase 2.5 — Settings and Profile full-page layers

Settings and Profile are static pages, so the whole bottom panel is captured as one full
page layer and blitted by GL. The layer is invalidated by `inputSeq` (any input), page,
rail/zone, selected row and clock. Login/keyboard/about overlays fall back to software.

Recorded frames on Settings:

```text
render 3.7–4.0ms
present 12.6–16.3ms
frame ~17.7ms
```

The low FPS number in the log is expected when the app is idle: no new frames are drawn
until input; the important steady-state frame cost is ~17.7ms.

## Fix — Settings showed the logged-out header

Two bugs in the Settings/Profile full-page path:

1. the GL present call still required a valid *cards* layer, so full-page layers were
   captured but never presented;
2. the full-page key only included input/row state, so the initial logged-out render was
   kept after the account loaded asynchronously.

The guard now accepts `glesFullPage`, and the key includes login/account/stats plus the
settings values. Verified by GL readback: Settings shows the logged-in avatar, name, Lv,
followers and the current toggles.
