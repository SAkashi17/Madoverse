#!/bin/sh
# Copies window-mode packs from the Mac's library into ipad/Packs (git-ignored), which the iPad app carries in its bundle.
# Usage: ipad/scripts/bundle-packs.sh [--library DIR] [PACK_ID ...]
#   --library DIR  the library to copy from (default: local/mac-library of this checkout)
#   PACK_ID        packs to copy (default: the window mode's three landscapes, door_fuji door_sea door_rain)
# Only the newest version of each pack is copied; packs already in ipad/Packs that are not named stay as they are.
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
root=$(cd "$here/.." && pwd)
library="$root/local/mac-library"
if [ "${1:-}" = "--library" ]; then
    library=$2
    shift 2
fi
[ $# -gt 0 ] || set -- door_fuji door_sea door_rain
mkdir -p "$here/Packs"
for id in "$@"; do
    case "$id" in */* | .* | "") echo "bundle-packs: not a pack id: $id" >&2; exit 2 ;; esac
    version=$(ls "$library/$id" 2>/dev/null | grep -E '^[0-9]+$' | sort -n | tail -1 || true)
    if [ -z "$version" ] || [ ! -f "$library/$id/$version/manifest.json" ]; then
        echo "bundle-packs: no pack $id in $library" >&2
        exit 1
    fi
    if grep -q '"mode" *: *"stereo"' "$library/$id/$version/manifest.json"; then
        echo "bundle-packs: $id is a stereo-mode pack (the iPad shows the window mode only)" >&2
        exit 1
    fi
    rm -rf "$here/Packs/$id"
    mkdir -p "$here/Packs/$id"
    cp -R "$library/$id/$version" "$here/Packs/$id/$version"
    echo "bundle-packs: $id/$version ($(du -sh "$here/Packs/$id" | cut -f1))"
done
