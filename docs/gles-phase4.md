# GLES compositor — Phase 4 overlays and regression

Branch: `perf/gles-ui`.

## Toast / load-more overlay

Toast and the "load more" pill no longer force the whole bottom panel back to software.
They are rendered into a transparent 1024×768 overlay and blended by the same GL pass as
the player progress overlay. Modal dialogs (keyboard/login/about/quality) still fall back
to software.

A test switch `BILIRGDS_GLES_DEMO_TOAST=1` repeats a toast on Home for verification.

## Full-page regression

Tested on the RG DS Plus after a clean rebuild:

- Home (GPU cards + toast overlay) — 56fps, no crash;
- History / Favourites — GPU cards;
- Search results — GPU cards/search chrome;
- Settings — full-page layer with correct logged-in header;
- Player Comments — comment layer + progress overlay, 56fps.

The stable path remains 56fps / 16.9ms frame; the atomic experiments are not enabled.
