#!/usr/bin/env bash
set -euo pipefail

project=$(cd -- "$(dirname -- "$0")/.." && pwd)
checkout="$project/.deps/everest"
upstream=https://github.com/EVerest/EVerest.git
revision=7d0b4870fa98284f7ea6bff6113a37f35df4501b

if [[ -d "$checkout/.git" ]]; then
    if [[ $(git -C "$checkout" rev-parse HEAD) == "$revision" && -f "$checkout/lib/everest/cbv2g/CMakeLists.txt" ]]; then
        exit 0
    fi
    echo "Existing EVerest checkout does not match $revision. Use a fresh checkout or set EVEREST_SOURCE_DIR." >&2
    exit 1
fi

mkdir -p "$project/.deps"
incoming=$(mktemp -d "$project/.deps/everest-incoming.XXXXXXXX")
trap 'rm -rf -- "$incoming"' EXIT
git -C "$incoming" init --quiet
git -C "$incoming" remote add origin "$upstream"
git -C "$incoming" sparse-checkout set lib/everest/cbv2g
git -C "$incoming" fetch --depth=1 origin "$revision"
git -C "$incoming" checkout --quiet --detach FETCH_HEAD
mv -- "$incoming" "$checkout"
