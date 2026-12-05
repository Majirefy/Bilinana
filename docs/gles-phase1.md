# GLES compositor — Phase 1 raw layers

Branch: `perf/gles-ui`. Phase 0 proved the bottom EGL/GBM surface and page flip.

## What was added

`src/gles_layer.{h,cpp}`:

- `GlesLayer`: RGBA8 pixels + dimensions;
- `readTextureLayer()`: reads a software-renderer cache target into RGBA;
- `readCanvasLayer()`: reads a canvas rectangle (used for chrome);
- `writeLayerPPM()`: diagnostic dump.

Capture is opt-in with `BILIRGDS_GLES_LAYERS=1`; `BILIRGDS_DUMP_LAYERS=1` writes
`data/gles-{top,cards,chrome}.ppm` once the three layers are valid.

Layers (home, current test):

| Layer | Size | Content |
|---|---|---|
| top | 1024×832 | top preview + app bar |
| cards | 884×1080 | card strip, focus frame, no chrome |
| chrome | 1024×768 | rail, app bar, home tabs, bottom mode bar, empty content |

## Verified on device

Headless capture on the RG DS Plus:

```text
[INFO] gles layers dump top=1 cards=1 chrome=1 dims=1024x832/884x1080/1024x768
```

The three PPMs were fetched and inspected:

- top: dark frosted preview + info card + app bar, correct colours;
- cards: 3-column strip with covers/placeholders and pink focus frame;
- chrome: rail/app bar/tabs/mode bar on an empty content background.

## Important note: SDL readback channel order

`SDL_RenderReadPixels(..., SDL_PIXELFORMAT_RGBA8888, ...)` on this software renderer
returns packed `0xRRGGBBAA` as little-endian bytes `A,B,G,R`. The first capture looked
red; `readTextureLayer`/`readCanvasLayer` now normalize to byte-order RGBA before storing.

## Next

Phase 2: upload these three layers as GL textures and compose the bottom panel on the
GPU. Scrolling will only change the cards texture offset.
