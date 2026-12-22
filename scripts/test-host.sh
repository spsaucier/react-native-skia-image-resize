#!/usr/bin/env bash
# Compile and run the resize/EXIF tests on Linux x64 against a prebuilt Skia.
# SKIA_DIR uses an existing build; SKIA_HOST_CACHE moves the download.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SKIA_DIR="${SKIA_DIR:-}"
CACHE="${SKIA_HOST_CACHE:-/tmp/skia-linux-host}"

if [[ -z "$SKIA_DIR" ]]; then
  SKIA_DIR="$CACHE"
  if [[ ! -f "$SKIA_DIR/out/Release-x64/libskia.a" ]]; then
    mkdir -p "$CACHE"
    ZIP="$CACHE/skia.zip"
    echo "Downloading Linux Skia prebuilt for host tests"
    curl -fsSL -o "$ZIP" \
      "https://github.com/HumbleUI/SkiaBuild/releases/download/m145-f2bc5d570a/Skia-m145-f2bc5d570a-linux-Release-x64.zip"
    unzip -qo "$ZIP" -d "$CACHE"
  fi
fi

OUT="$ROOT/host/build"
mkdir -p "$OUT"

LIBS=(
  "$SKIA_DIR/out/Release-x64/libskia.a"
  "$SKIA_DIR/out/Release-x64/libskcms.a"
  "$SKIA_DIR/out/Release-x64/libpng.a"
  "$SKIA_DIR/out/Release-x64/libjpeg.a"
  "$SKIA_DIR/out/Release-x64/libwebp.a"
  "$SKIA_DIR/out/Release-x64/libwebp_sse41.a"
  "$SKIA_DIR/out/Release-x64/libzlib.a"
  "$SKIA_DIR/out/Release-x64/libwuffs.a"
)

g++ -std=c++20 -O1 -g -DSK_RELEASE=1 -DSK_GANESH=1 \
  -I "$ROOT/cpp/resize" -I "$SKIA_DIR" \
  "$ROOT/host/test_resize.cpp" \
  "$ROOT/cpp/resize/ImageResize.cpp" \
  -Wl,--start-group "${LIBS[@]}" -Wl,--end-group \
  -lpthread -ldl \
  -o "$OUT/test_resize"

"$OUT/test_resize"
