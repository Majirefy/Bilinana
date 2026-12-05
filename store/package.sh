#!/bin/sh
# Build the self-contained Store/Ports zip. Runtime libraries are staged in
# store/runtime (see store/README.md); they are release inputs, not committed.
set -eu
SELF_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
APP_DIR=$(CDPATH= cd -- "$SELF_DIR/.." && pwd)
VERSION=$(tr -d '[:space:]' < "$SELF_DIR/VERSION")
BIN="${BILINANA_BIN:-$APP_DIR/build/bili-rg-ds-plus-banana}"
ASSETS="${BILINANA_ASSETS:-$APP_DIR/assets}"
RUNTIME="${BILINANA_RUNTIME:-$SELF_DIR/runtime}"
OUT="${BILINANA_OUT:-$APP_DIR/dist}"
STAGE="$OUT/pkg"
APP="$STAGE/Bilinana"

[ -x "$BIN" ] || { echo "missing binary: $BIN" >&2; exit 1; }
[ -d "$ASSETS" ] || { echo "missing assets: $ASSETS" >&2; exit 1; }
[ -d "$RUNTIME/mpv/lib" ] || { echo "missing runtime/mpv/lib (see store/README.md)" >&2; exit 1; }
[ -d "$RUNTIME/ass-libs" ] || { echo "missing runtime/ass-libs" >&2; exit 1; }
[ -d "$RUNTIME/stubs" ] || { echo "missing runtime/stubs" >&2; exit 1; }

rm -rf "$STAGE"
mkdir -p "$APP/bin" "$APP/lib/mpv" "$APP/lib/ass" "$APP/lib/stubs" "$APP/data" "$APP/cache"
cp "$BIN" "$APP/bin/bilinana"
chmod +x "$APP/bin/bilinana"
cp -a "$ASSETS/." "$APP/assets/"
# Keep the CA bundle next to assets so the static OpenSSL build can verify B站.
if [ -f "$SELF_DIR/../assets/ca.pem" ]; then cp "$SELF_DIR/../assets/ca.pem" "$APP/assets/ca.pem"; fi
cp -a "$RUNTIME/mpv/lib/." "$APP/lib/mpv/"
cp -a "$RUNTIME/ass-libs/." "$APP/lib/ass/"
cp -a "$RUNTIME/stubs/." "$APP/lib/stubs/"
cp "$SELF_DIR/launch.sh" "$APP/launch.sh"
cp "$SELF_DIR/fonts.conf" "$APP/fonts.conf"
cp "$SELF_DIR/VERSION" "$APP/VERSION"
cp "$SELF_DIR/Bilinana.sh" "$STAGE/Bilinana.sh"
chmod +x "$APP/launch.sh" "$STAGE/Bilinana.sh"
mkdir -p "$OUT"
ZIP="$OUT/Bilinana-$VERSION-aarch64.zip"
rm -f "$ZIP"
(cd "$STAGE" && zip -qr "$ZIP" Bilinana.sh Bilinana)
echo "$ZIP"
