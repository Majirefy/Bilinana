#!/bin/sh
# BiliRGDSPlus 启动脚本（RG DS Plus 双屏）
#
# 部署布局：
#   /mnt/mmc/Roms/APPS/BiliRGDSPlus.sh    <- 本脚本（前端菜单入口）
#   /mnt/mmc/Roms/APPS/BiliRGDSPlus/      <- 应用目录
set -u

SELF_DIR="$(cd "$(dirname "$0")" && pwd)"
APP_DIR="$SELF_DIR/BiliRGDSPlus"
[ -d "$APP_DIR" ] || APP_DIR="$SELF_DIR"
APP_BIN="$APP_DIR/bili-rg-ds-plus"

# 运行中不能覆盖二进制：更新版本先传成 .new，下次启动时替换
if [ -f "$APP_BIN.new" ]; then
  mv -f "$APP_BIN.new" "$APP_BIN" 2>/dev/null || true
fi

if [ ! -x "$APP_BIN" ]; then
  echo "BiliRGDSPlus: 未找到可执行文件 $APP_BIN"
  exit 1
fi

mkdir -p "$APP_DIR/data" "$APP_DIR/cache" 2>/dev/null || true

# /mnt/mmc 只读 vfat：remount 后才能写日志/配置
if ! touch "$APP_DIR/data/.wtest" 2>/dev/null; then
  mount -o remount,rw /mnt/mmc 2>/dev/null || true
  touch "$APP_DIR/data/.wtest" 2>/dev/null || true
fi
rm -f "$APP_DIR/data/.wtest" 2>/dev/null || true

# 前端启动器会打开 tpctrl（禁用触摸），这里清掉
if [ -e /sys/class/anbernic_misc/tpctrl ]; then
  echo 0 > /sys/class/anbernic_misc/tpctrl 2>/dev/null || true
fi

export BILIRGDS_ROOT="$APP_DIR"
export BILIRGDS_DATA="$APP_DIR/data"
export BILIRGDS_CACHE="$APP_DIR/cache"
export SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-offscreen}"
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/var/run}"
export WAYLAND_DISPLAY="${WAYLAND_DISPLAY:-wayland-0}"

cd "$APP_DIR" || exit 1

LOG="$APP_DIR/data/bili-rg-ds-plus.out"
touch "$LOG" 2>/dev/null || LOG="/tmp/bili-rg-ds-plus.out"

exec "$APP_BIN" "$@" >> "$LOG" 2>&1
