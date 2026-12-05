#!/bin/sh
# BananaOS Store launcher for Bilinana.
SELF_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cd "$SELF_DIR" || exit 1

# Some firmware releases park the panels in a low-power state before handing
# the display to a Store app; restore panel power the same way Ports do.
BL=$(cat /run/banana/panel-off 2>/dev/null)
if [ -n "$BL" ] && [ -w "$BL/bl_power" ]; then
  echo 0 > "$BL/bl_power" 2>/dev/null
  rm -f /run/banana/panel-off
fi

mkdir -p data cache
export BILIRGDS_ROOT="$SELF_DIR"
export BILIRGDS_DATA="$SELF_DIR/data"
export BILIRGDS_CACHE="$SELF_DIR/cache"
export BILIRGDS_SOFT_DECODE=1
export BILIRGDS_GLES_COMPOSITE=1
export BILIRGDS_GLES_SKIP_SOFTWARE=1
export FONTCONFIG_FILE="$SELF_DIR/fonts.conf"
export LD_LIBRARY_PATH="$SELF_DIR/lib/mpv:$SELF_DIR/lib/ass:$SELF_DIR/lib/stubs:${LD_LIBRARY_PATH:-}"
exec "$SELF_DIR/bin/bilinana" "$@" >> "$SELF_DIR/bilinana.log" 2>&1
