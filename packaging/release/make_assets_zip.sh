#!/usr/bin/env bash
# Build the Lem runtime assets archive used by FetchLemAssets.cmake.
# Usage: make_assets_zip.sh [assets-source-dir] [out.zip]
# The source dir defaults to $LEM_ASSETS_SRC or ../voxcore_assets/lem.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
VERSION="$(sed -n 's/^project(EuroFriendLem VERSION \([^ ]*\).*/\1/p' "$ROOT/plugin/CMakeLists.txt" | head -1)"
VERSION="${VERSION:-1.0.0}"
SRC="${1:-${LEM_ASSETS_SRC:-$ROOT/../voxcore_assets/lem}}"
OUT="${2:-$ROOT/dist/lem-phascogale-assets-$VERSION.zip}"

for f in units_phascogale.vxb LICENSE README.md; do
    [ -f "$SRC/$f" ] || { echo "error: missing $SRC/$f" >&2; exit 1; }
done
[ -d "$SRC/phascogale_wavs" ] || { echo "error: missing $SRC/phascogale_wavs" >&2; exit 1; }

mkdir -p "$(dirname "$OUT")"
OUT_ABS="$(cd "$(dirname "$OUT")" && pwd)/$(basename "$OUT")"
rm -f "$OUT_ABS"
(cd "$SRC" && zip -r -1 -q "$OUT_ABS" units_phascogale.vxb phascogale_wavs LICENSE README.md)
echo "Built: $OUT_ABS"
sha256sum "$OUT_ABS"
echo "Pin this SHA-256 in plugin/cmake/FetchLemAssets.cmake (or pass EUROFRIEND_ASSETS_SHA256)."
