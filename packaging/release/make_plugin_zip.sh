#!/usr/bin/env bash
# Pack a built EuroFriendLem.vst3 bundle as a manual-install zip.
# Usage: make_plugin_zip.sh <bundle> <platform-label> <out.zip> <version>
set -euo pipefail

if [ "$#" -ne 4 ]; then
    echo "usage: $0 <EuroFriendLem.vst3> <platform-label> <out.zip> <version>" >&2
    exit 2
fi

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUNDLE="$1"
PLATFORM="$2"
OUT="$3"
VERSION="$4"

[ -d "$BUNDLE" ] || { echo "error: bundle not found: $BUNDLE" >&2; exit 1; }
[ -f "$ROOT/LICENSE" ] || { echo "error: missing $ROOT/LICENSE" >&2; exit 1; }
[ -f "$ROOT/THIRD_PARTY_NOTICES.md" ] || { echo "error: missing THIRD_PARTY_NOTICES.md" >&2; exit 1; }

mkdir -p "$(dirname "$OUT")"
OUT_ABS="$(cd "$(dirname "$OUT")" && pwd)/$(basename "$OUT")"
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT

cp -a "$BUNDLE" "$STAGE/EuroFriendLem.vst3"
sed -e "s/@VERSION@/$VERSION/g" -e "s/@PLATFORM@/$PLATFORM/g" \
    "$ROOT/packaging/release/README.txt" > "$STAGE/README.txt"
cp "$ROOT/LICENSE" "$STAGE/LICENSE"
cp "$ROOT/THIRD_PARTY_NOTICES.md" "$STAGE/THIRD_PARTY_NOTICES.md"

rm -f "$OUT_ABS"
(cd "$STAGE" && zip -r -1 -q "$OUT_ABS" EuroFriendLem.vst3 README.txt LICENSE THIRD_PARTY_NOTICES.md)
echo "Built: $OUT_ABS"
sha256sum "$OUT_ABS"
