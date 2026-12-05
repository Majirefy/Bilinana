# GLES compositor — Phase 0 probe

Branch: `perf/gles-ui` (experimental; `main` remains frozen at 1.0.0).

## Goal

Prove that the **bottom panel** can be driven through EGL/GBM + DRM page flip, alongside
the existing top-panel EGL/GBM video path. No UI code is changed yet.

## Implementation

- `BananaDrm::initEglBottom()` creates a second GBM surface/EGL surface and context for
  `bottom_` before `DRM_IOCTL_SET_MASTER` (same ordering constraint as the top surface).
- `BananaDrm::probeBottomGL(seconds)`:
  - makes the bottom EGL context current;
  - clears to a solid pink;
  - `eglSwapBuffers`, locks the GBM front buffer, adds a DRM FB and page-flips bottom;
  - logs `banana drm: bottom EGL/GBM ready` and `bottom GL probe flip=1`;
  - releases the FB/BO before exit.
- `BILIRGDS_GLES_PROBE=1` runs the probe from `main` and exits; it never initializes the
  normal UI.

## Test on the handheld

The app must be started from the BananaOS menu/Ports (the menu releases DRM):

```sh
/data/roms/ports/GLESProbe.sh
```

The bottom panel should be solid pink for 6 seconds, then return to the menu. Logs:

```text
banana drm: bottom EGL/GBM ready 1024x768
banana drm: bottom GL probe flip=1 fb=...
gles probe: ok
```

If `initEglBottom` or `eglCreateWindowSurface` fails, the bottom GPU path is not viable
with the current driver and the hybrid design must fall back to dumb buffers.

## Next phase

Only after this probe is confirmed on hardware:

1. expose top/cards/chrome as raw RGBA layers;
2. upload them as GL textures;
3. compose scroll by GPU texture offset;
4. keep a software fallback via an env flag.

## Result — 2026-12-05

Hardware: RG DS Plus, BananaOS 0.6.0, kernel `7.2.7-banana`.

```text
[INFO] banana drm: DSI-1 1024x768 crtc=71
[INFO] banana drm: DSI-2 1024x768 crtc=72
[INFO] banana drm: bottom EGL/GBM ready 1024x768
[INFO] banana drm: ready top DSI-2 1024x768 bottom DSI-1 1024x768
[INFO] banana drm: bottom GL probe flip=1 fb=83
[INFO] gles probe: ok
banana-ui: game ended after 6 s (status 0), ...
```

The bottom panel was driven by EGL/GBM and the page flip succeeded. The probe exits
cleanly and the menu returns. This unblocks Phase 1 (raw RGBA layers + texture upload).

Test artifact: `/data/roms/ports/GLESProbe.sh` and
`/data/bili-test/prebuilt/bili-gles-probe` on the handheld.
