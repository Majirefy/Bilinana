#!/bin/sh
# 打包成设备可用的部署目录：
#   dist/Roms/APPS/BiliRGSDPlus.sh    <- 启动脚本
#   dist/Roms/APPS/BiliRGSDPlus/      <- 应用目录
set -eu
SELF_DIR="$(cd "$(dirname "$0")" && pwd)"
OUT_ROOT="${1:-$SELF_DIR/dist}"
APPS_DIR="$OUT_ROOT/Roms/APPS"
OUT_DIR="$APPS_DIR/BiliRGSDPlus"
VERSION="$(cat "$SELF_DIR/version.txt" 2>/dev/null || echo 0.1.0)"
cd "$SELF_DIR"

if [ ! -f build/bili-rg-sd-plus-static ]; then
  echo "[package] 未找到 build/bili-rg-sd-plus-static，先编译静态版"
  make static -j"$(nproc 2>/dev/null || echo 2)"
fi

echo "[package] version=$VERSION"
rm -rf "$OUT_DIR"
mkdir -p "$OUT_DIR/cache" "$OUT_DIR/data"
cp build/bili-rg-sd-plus-static "$OUT_DIR/bili-rg-sd-plus"
cp -a assets "$OUT_DIR/"
if [ -d vendor/mpv ]; then
  cp -RL vendor/mpv "$OUT_DIR/"
  chmod +x "$OUT_DIR/mpv/bin/mpv"
fi
cp BiliRGSDPlus.sh "$APPS_DIR/BiliRGSDPlus.sh"
mkdir -p "$APPS_DIR/Imgs"
cp assets/icon-300.png "$APPS_DIR/Imgs/BiliRGSDPlus.png"
chmod +x "$OUT_DIR/bili-rg-sd-plus" "$APPS_DIR/BiliRGSDPlus.sh"
echo "[package] 产物："
find "$OUT_DIR" -maxdepth 2 -type f | sed 's/^/  /'
du -sh "$APPS_DIR" 2>/dev/null || true
