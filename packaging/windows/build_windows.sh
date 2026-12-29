#!/usr/bin/env bash
# Cross-build the Windows x64 VST3 and its NSIS installer from Linux.
#
# Requirements (Ubuntu/Debian):
#   sudo apt-get install mingw-w64 nsis cmake ninja-build wine
# Compiler names can be adjusted in plugin/cmake/toolchains/mingw-w64.cmake.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build_win}"
TOOLCHAIN="$ROOT/plugin/cmake/toolchains/mingw-w64.cmake"
JOBS="${JOBS:-$(nproc)}"
VERSION="$(sed -n 's/^project(EuroFriendLem VERSION \([^ ]*\).*/\1/p' "$ROOT/plugin/CMakeLists.txt" | head -1)"
VERSION="${VERSION:-0.1.0}"
OUT_DIR="${OUT_DIR:-$ROOT/dist}"

if ! command -v x86_64-w64-mingw32-g++-posix >/dev/null 2>&1 && \
   ! command -v x86_64-w64-mingw32-g++ >/dev/null 2>&1; then
    echo "error: MinGW-w64 x86_64 compiler not found in PATH" >&2
    exit 1
fi
command -v makensis >/dev/null || { echo "error: makensis not found (install nsis)" >&2; exit 1; }

# The SDK's Windows post-build step calls Windows `attrib +s`. During a Linux
# cross-build it is harmless to skip it.
SHIMS="$BUILD_DIR/toolshims"
mkdir -p "$SHIMS"
if ! command -v attrib >/dev/null 2>&1; then
    printf '#!/bin/sh\nexit 0\n' > "$SHIMS/attrib"
    chmod +x "$SHIMS/attrib"
    export PATH="$SHIMS:$PATH"
fi

cmake -S "$ROOT/plugin" -B "$BUILD_DIR" -G Ninja \
    -DCMAKE_MAKE_PROGRAM="$(command -v ninja)" \
    -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" \
    -DCMAKE_BUILD_TYPE=Release \
    -DEUROFRIEND_BUNDLE_TAKES=ON
cmake --build "$BUILD_DIR" --target EuroFriendLem -j "$JOBS"

BUNDLE="$BUILD_DIR/VST3/Release/EuroFriendLem.vst3"
if [ ! -f "$BUNDLE/Contents/x86_64-win/EuroFriendLem.vst3" ]; then
    echo "error: built Windows bundle not found at $BUNDLE" >&2
    exit 1
fi

# moduleinfo.json is normally produced by moduleinfotool.exe in the SDK's
# Windows post-build; run the same Windows tool through Wine here.
cmake --build "$BUILD_DIR" --target moduleinfotool -j "$JOBS"
if command -v wine >/dev/null 2>&1; then
    WINEDEBUG=-all wine "$BUILD_DIR/bin/moduleinfotool.exe" -create -version "$VERSION" \
        -path "$BUNDLE" -output "$BUNDLE/Contents/Resources/moduleinfo.json" >/dev/null 2>&1 || \
        echo "warning: moduleinfotool failed under Wine; moduleinfo.json not generated" >&2
else
    echo "warning: wine not found; moduleinfo.json not generated" >&2
fi

OUT_FILE="${OUT_FILE:-$OUT_DIR/EuroFriendLem-Setup-$VERSION-x64.exe}"
makensis \
    -DVERSION="$VERSION" \
    -DSOURCE_DIR="$BUNDLE" \
    -DOUTPUT_FILE="$OUT_FILE" \
    -DLICENSE_FILE="$ROOT/packaging/windows/NOTICE.txt" \
    -DCODE_LICENSE_FILE="$ROOT/LICENSE" \
    -DNOTICES_FILE="$ROOT/THIRD_PARTY_NOTICES.md" \
    "$ROOT/packaging/windows/EuroFriendLem.nsi"
echo "Built: $OUT_FILE"
sha256sum "$OUT_FILE"

if [ "${PORTABLE_ZIP:-0}" = "1" ]; then
    mkdir -p "$OUT_DIR"
    bash "$ROOT/packaging/release/make_plugin_zip.sh" \
        "$BUNDLE" "Windows x64" "$OUT_DIR/EuroFriendLem-$VERSION-win64-portable.zip" "$VERSION"
fi
