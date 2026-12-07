#!/bin/bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build/macos-release}"

for package in cmake ninja qt sound-touch curl dav1d pkgconf; do
  if ! brew list --versions "$package" >/dev/null 2>&1; then
    echo "缺少依赖：brew install $package" >&2
    exit 1
  fi
done

QT_PREFIX="${QT_PREFIX:-$(brew --prefix qt)}"
FFMPEG_ROOT="${FFMPEG_ROOT:-$ROOT/third_party/ffmpeg/macos/ffmpeg-${FFMPEG_VERSION:-9.0.2}-minimal}"
if [[ ! -x "$FFMPEG_ROOT/bin/ffmpeg" ]] || ! "$FFMPEG_ROOT/bin/ffmpeg" -hide_banner -decoders 2>/dev/null | grep -w libdav1d >/dev/null; then
  "$ROOT/scripts/build-ffmpeg-macos.sh"
fi
SOUNDTOUCH_ROOT="${SOUNDTOUCH_ROOT:-$(brew --prefix sound-touch)}"
CURL_ROOT="${CURL_ROOT:-$(brew --prefix curl)}"

cmake -S "$ROOT" -B "$BUILD_DIR" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$QT_PREFIX" \
  -DFFMPEG_ROOT="$FFMPEG_ROOT" \
  -DSOUNDTOUCH_ROOT="$SOUNDTOUCH_ROOT" \
  -DCURL_ROOT="$CURL_ROOT"

cmake --build "$BUILD_DIR" --parallel
if [[ ! -e "$BUILD_DIR/lib" ]]; then
  ln -s "$FFMPEG_ROOT/lib" "$BUILD_DIR/lib"
fi
if [[ ! -e "$BUILD_DIR/bin/lapian.app/Contents/lib" ]]; then
  ln -s "$FFMPEG_ROOT/lib" "$BUILD_DIR/bin/lapian.app/Contents/lib"
fi
ctest --test-dir "$BUILD_DIR" --output-on-failure
