#!/bin/sh
# Builds SDL2 as a static library into build/sdl2 for a release build of the launcher (cmake -DVE_STATIC_SDL=ON):
# the binary then needs no SDL2 installed. On Linux SDL2 loads X11, Wayland and the audio backends at run time, so
# their development headers are needed here (see .github/workflows/release.yml) but nothing extra on players' PCs.
# Needs deps/sdl from: python3 -I tools/get_deps.py --sdl
set -e
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
VER=2.30.12
OUT="$ROOT/build/sdl2"
WORK="$ROOT/build/sdl2-src"
rm -rf "$WORK" "$OUT"
mkdir -p "$WORK"
tar -xzf "$ROOT/deps/sdl/SDL2-$VER.tar.gz" -C "$WORK"
PLATFORM=
if [ "$(uname)" = Darwin ]; then
    PLATFORM="-DCMAKE_OSX_DEPLOYMENT_TARGET=13.3 -DCMAKE_OSX_ARCHITECTURES=arm64"
fi
# shellcheck disable=SC2086
cmake -G Ninja -S "$WORK/SDL2-$VER" -B "$WORK/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$OUT" \
    -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TEST=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON $PLATFORM
ninja -C "$WORK/build" install
cp "$WORK/SDL2-$VER/LICENSE.txt" "$OUT/LICENSE.txt"
echo "==> $OUT"
