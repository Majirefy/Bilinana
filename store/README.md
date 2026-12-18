# Bilinana — BananaOS Store package

This directory is the Store submission and release tooling for **Bilinana 1.1.7**.

## Versioning and branches

`VERSION` is the single source of truth for the release version. Use Semantic
Versioning: `MAJOR.MINOR.PATCH`.

- `main` — only Store-ready releases. Fast-forward from a release branch; never
  develop directly on it.
- `develop` — integration for the next release (current work).
- `feature/<name>` — one feature; merge into `develop` via PR.
- `fix/<name>` — small fixes; merge into `develop`.
- `release/<major>.<minor>` — stabilization only; tag `v<version>` here.
- `hotfix/<version>` — emergency fix from the tag, then tag `v<version>`.

Every Store release is a tag `vX.Y.Z` with the asset
`Bilinana-X.Y.Z-aarch64.zip`. The Store catalog uses that tag and asset pattern.
Version 1.0.0 is frozen; 1.1.0 adds the GPU UI compositor and interaction fixes; 1.1.1 updates the icon; 1.1.5 matches Qmunana's top-screen blur.

## Store-required content

| Content | Location / value |
|---|---|
| App id | `bilinana` |
| Tile name | `Bilinana` |
| Devices | `rgds-plus`, `rgds` |
| Icon | `store/apps/bilinana/icon.png` (32×32) |
| Screenshots | `store/apps/bilinana/screen-*.png` (320×240) |
| Catalog entry | `store/catalog-entry.json` (merge into upstream `catalog.json`) |
| Release asset | `Bilinana-{version}-aarch64.zip` |
| Package root | `Bilinana/` |
| Entry point | `launch.sh`, `bin/bilinana` |
| Version file | `VERSION` |
| Retained data | `data/`, `cache/` |
| Tile media | `assets/icon-256.png` |

The release zip contains:

```
Bilinana.sh                 # optional manual Ports entry
Bilinana/
  bin/bilinana              # aarch64 executable
  launch.sh
  VERSION
  fonts.conf                # relative paths: assets/fonts, cache/fontconfig
  assets/                   # icons, fonts, emoji, CA bundle
  lib/mpv/                  # libmpv + FFmpeg
  lib/ass/                  # libass + fontconfig/fribidi/harfbuzz...
  lib/stubs/                # wayland/pulse/egl stubs used by libmpv
  data/ cache/              # keep across updates
```

The Store extracts only `Bilinana/` and creates its own tile entry; `Bilinana.sh`
is for users who install the zip as a Port.

## Build the release package

Runtime libraries are release inputs and are intentionally not committed. Put
them under `store/runtime/` (or set `BILINANA_RUNTIME`):

```sh
# from the device / a Bili package
store/runtime/mpv/lib/
store/runtime/ass-libs/
store/runtime/stubs/
```

Then:

```sh
# build the aarch64 binary with your normal BANANA build (see ../BANANAOS.md)
./store/package.sh
./store/validate.sh dist/Bilinana-1.1.7-aarch64.zip
```

`package.sh` builds `dist/Bilinana-1.1.7-aarch64.zip`. Upload that file to the
GitHub release tagged `v1.1.7`; the Store then installs/updates from the tag.

## Submission checklist

- [ ] `VERSION` and `version.txt` match; UI About row shows the same version.
- [ ] Binary is aarch64 and runs from the extracted folder with its bundled libs.
- [ ] `fonts.conf` uses relative paths and fonts load.
- [ ] `data/` and `cache/` are in `package.keep`.
- [ ] Catalog JSON validates; icon/screenshots decode; screenshot size 320×240.
- [ ] Tag `vX.Y.Z`; asset name matches `Bilinana-{version}-aarch64.zip`.
- [ ] Merge `catalog-entry.json` into the BananaOS Store catalog (do not replace
      the upstream catalog with `catalog.json`).

## Notes

- The app needs internet access for Bilibili APIs and CDN; login is optional.
- Video decoding is CPU-only on current BananaOS kernels (no V4L2/MPP device);
  720p AVC is recommended.
- Bilibili content and account data remain in the app/cache; see `PRIVACY.md`.
