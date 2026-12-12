#!/bin/bash
# 在掌机上的 ubuntu chroot 里编 Bilinana（BANANA 后端），不需要 Linux 电脑。
# 用法（在电脑上）：ssh root@192.168.5.16 'chroot /data/build/mnt /bin/bash /work/bili/build-dev.sh'
set -e
cd /work/bili
mkdir -p build/obj

SRCS="core http platform banana_drm ui ui_kit mock app danmaku main bili_api qrcodegen \
data playurl video volume ime quality live gles_layer"

FLAGS="-O1 -g -std=c++17 -DBANANA -D_REENTRANT -Isrc -Isrc/third_party -Iinclude \
-I/usr/include/SDL2 -I/usr/include/libdrm -I/usr/include/freetype2 -Wno-vexing-parse"

echo "== objects =="
for s in $SRCS; do echo "$s"; done | xargs -P 2 -I{} sh -c \
  "g++ $FLAGS -c src/{}.cpp -o build/obj/{}.o 2> build/obj/{}.log || { echo 'FAIL {}'; cat build/obj/{}.log; exit 1; }"

echo "== link =="
g++ build/obj/*.o -o build/bilinana \
  -L/work/bili/lib -lmpv -lSDL2_ttf -lSDL2 -lfreetype -lssl -lcrypto -lz \
  -lEGL -lGLESv2 -lgbm -ldrm -lm -ldl -lpthread \
  -Wl,-rpath,'$ORIGIN/../lib/mpv' -Wl,-rpath,/usr/lib -no-pie

ls -l build/bilinana
echo BUILD_OK
