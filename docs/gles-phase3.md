# GLES compositor — Phase 3 player comments

Branch: `perf/gles-ui`.

The player page now has a hybrid path for the Comments tab:

- full player chrome (left transport/settings + right panel/tabs + mode bar) is captured
  as one bottom layer;
- the comment rows are captured into a 1024×N RGBA layer with a transparent background;
- GL blends the comment layer over the chrome and scrolls it by texture-coordinate offset;
- video keeps using the existing top-panel video path.

Layers are built only when comments/content/selection change; pure comment scrolling is
GPU-only. `BILIRGDS_GLES_DEMO_COMMENT=1` drives a scroll benchmark.

Verified on device:

```text
bottom gles chrome=1024x768 cards=1024x2262 scroll=168..1608
fps 56.0
frame 16.9ms
render 5.5–5.6ms
present 11.0ms
```

`docs/screenshots/gles-player.png` is a GL readback of the player Comments tab.

Known limitation: while video is playing, `pos` is part of the chrome key, so the full
player chrome is rebuilt about once per second (progress/time update). That frame is
expensive; splitting the dynamic progress area into its own small layer is the next step.

## Phase 3.1 — dynamic progress overlay

The player chrome no longer includes the progress bar / time / stats. Those are built into
a small transparent 1024×768 overlay layer and blended by GL after the comment layer. The
chrome key no longer contains `pos`, so playback does not rebuild the full player once per
second.

This exposed an ABI bug during testing (adding an App field without a full rebuild caused a
crash in `Canvas::fill`); a full clean rebuild fixed it and the player path is stable again.

Verified continuous comment scroll with the overlay enabled:

```text
fps 56.0
frame 16.8ms
render 5.4–5.6ms
present 11.0–11.2ms
```
