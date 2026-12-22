#!/usr/bin/env bash
# Build the measurement addon on Linux x64, with the Skia prebuilt that
# scripts/test-host.sh downloads. Run that script and `npm install` here first.
set -euo pipefail

PERF="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(dirname "$PERF")"
SKIA_DIR="${SKIA_DIR:-${SKIA_HOST_CACHE:-/tmp/skia-linux-host}}"
LIB="$SKIA_DIR/out/Release-x64"

mkdir -p "$PERF/build"
g++ -std=c++20 -O2 -fPIC -shared -w -DSK_RELEASE=1 -DSK_GANESH=1 \
  -I "$ROOT/cpp/resize" -I "$SKIA_DIR" \
  -I "$PERF/node_modules/node-api-headers/include" \
  "$PERF/addon.cpp" "$ROOT/cpp/resize/ImageResize.cpp" \
  -Wl,--exclude-libs,ALL -Wl,-Bsymbolic \
  -Wl,--start-group \
  "$LIB"/lib{skia,skcms,png,jpeg,webp,webp_sse41,zlib,wuffs}.a \
  -Wl,--end-group -lpthread -ldl \
  -o "$PERF/build/perf.node"
echo "built $PERF/build/perf.node"
