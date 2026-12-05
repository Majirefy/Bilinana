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
