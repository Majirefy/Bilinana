# Player flicker and Dynamic touch fixes

## Top-panel flicker when opening Comments during playback

The bottom GL compositor leaves its EGL context current. `BananaDrm::presentVideo()` then
called libmpv's GL render callback without switching back to the top EGL context, so the
video could render into the wrong surface/context and the top panel flashed.

`presentVideo()` now makes the top EGL context current before calling
`duo::bananaMpvRender`.

## Dynamic page touch

The Dynamic page had no touch drag path: `touchListFor()`/`touchKindAt()` only cover the
fixed video grids. Added a dedicated handler:

- left feed: vertical drag updates `dynScroll`, tap selects a dynamic;
- right comments: vertical drag updates `dynCommentScroll`, tap selects/expands a comment;
- release velocity feeds a dedicated dynamic inertia path;
- image overlay tap still closes the overlay.

Test port: `/data/roms/ports/GLESDynamic.sh`.

## Follow-up: Dynamic touch was swallowed

The first Dynamic handler was called too late: an in-progress `touchDragActive` entered the
fixed-grid branch, `touchListFor(kind=5/6)` failed, and that branch cleared the drag and
returned. Dynamic touches are now dispatched before the grid drag branch. A temporary
`dyn touch press` log confirms the handler is reached.

## Top flicker root cause

The player composite branch still called `presentTopGles()` with the cached preview on
every GPU frame. While video was active, the top panel alternated between libmpv video
and the cached preview, producing the flicker. Player pages now skip the top GL preview;
the top panel is owned by the video path.

## Parts panel

- Parts / related lists now have touch drag + inertia and tap selection (`touchListKind`
  7/8, dispatched before the generic grid drag).
- The selected parts row now uses the same fill/border geometry as a selected comment:
  inset `panel.x+18`, width `panel.w-32`, `SURFACE2` fill, 2px `ACCENT` outline.
- Comment timestamps are inset from the focus frame (`-30` in the player, `-28` in the
  dynamic panel) so the outline no longer covers the date.
