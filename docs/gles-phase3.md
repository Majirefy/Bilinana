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
