#!/usr/bin/env bash
# Build the self-contained Linux x64 VST3 bundle and its manual-install zip.
#
# Lem runtime assets are resolved by plugin/cmake/FetchLemAssets.cmake:
# local -DEUROFRIEND_ASSETS_DIR / VOXCORE_ASSETS, or a cached verified download.
# Extra CMake arguments can be passed through, e.g.:
#   EUROFRIEND_ASSETS_DIR=/path/to/lem packaging/linux/build_linux.sh
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build_vst3}"
OUT_DIR="${OUT_DIR:-$ROOT/dist}"
JOBS="${JOBS:-$(nproc)}"
VERSION="$(sed -n 's/^project(EuroFriendLem VERSION \([^ ]*\).*/\1/p' "$ROOT/plugin/CMakeLists.txt" | head -1)"
VERSION="${VERSION:-1.0.0}"

cmake -S "$ROOT/plugin" -B "$BUILD_DIR" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DEUROFRIEND_BUNDLE_TAKES=ON \
    "$@"
cmake --build "$BUILD_DIR" --target EuroFriendLem -j "$JOBS"

BUNDLE="$BUILD_DIR/VST3/Release/EuroFriendLem.vst3"
[ -d "$BUNDLE" ] || { echo "error: bundle not found: $BUNDLE" >&2; exit 1; }
mkdir -p "$OUT_DIR"
bash "$ROOT/packaging/release/make_plugin_zip.sh" \
    "$BUNDLE" "Linux x64" "$OUT_DIR/EuroFriendLem-$VERSION-linux-x64.zip" "$VERSION"
