#!/bin/sh
BL=$(cat /run/banana/panel-off 2>/dev/null)
if [ -n "$BL" ] && [ -w "$BL/bl_power" ]; then
    echo 0 > "$BL/bl_power" 2>/dev/null
    rm -f /run/banana/panel-off
fi
cd /data/bili-test/prebuilt || exit 1
export BILIRGDS_ROOT=$PWD
export BILIRGDS_DATA=$PWD/data
export BILIRGDS_CACHE=$PWD/cache
export SDL_BANANA_TOP=DSI-2
exec ./bili-rg-ds-plus-banana >> /data/bili-test/bili-banana.log 2>&1
