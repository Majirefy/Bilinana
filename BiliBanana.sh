#!/bin/sh
# Bili UI + video on BananaOS. Requires the libmpv bundle at
# /data/bili-test/prebuilt/mpv/lib and the stub libs in /data/bili-test/stubs.
BL=$(cat /run/banana/panel-off 2>/dev/null)
if [ -n "$BL" ] && [ -w "$BL/bl_power" ]; then
    echo 0 > "$BL/bl_power" 2>/dev/null
    rm -f /run/banana/panel-off
fi
cd /data/bili-test/prebuilt || exit 1
export BILIRGDS_ROOT=$PWD
export BILIRGDS_DATA=$PWD/data
export BILIRGDS_CACHE=$PWD/cache
export BILIRGDS_SOFT_DECODE=1
export FONTCONFIG_FILE=/data/bili-test/fonts.conf
export LD_LIBRARY_PATH=/data/bili-test/prebuilt/mpv/lib:/data/bili-test/ass-libs:/data/bili-test/stubs
exec ./bili-banana >> /data/bili-test/bili-banana.log 2>&1
