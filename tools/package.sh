#!/usr/bin/env bash
# Build and package one MPC CPU target through the shared release pipeline.
#   tools/package.sh armv7|aarch64 [version]
set -euo pipefail
cd "$(dirname "$0")/.."

ARCH="${1:-all}"
VER="${2:-1.0.0}"
if [ "${D50_BUILD_STAMPED:-0}" != "1" ]; then
    python3 tools/build_stamp.py
    export D50_BUILD_STAMPED=1
fi
if [ "$ARCH" = "all" ]; then
    "$0" armv7 "$VER"
    "$0" aarch64 "$VER"
    exit 0
fi
case "$ARCH" in
    armv7) SO="vst/build/d50+.so" ;;
    aarch64) SO="vst/build/aarch64/d50+.so" ;;
    *) echo "usage: tools/package.sh [all|armv7|aarch64] [version]"; exit 1 ;;
esac

ROOT="$(pwd)"
MV="vendor/mpc-vst-plugins"
if [ ! -f Content/d50+.db ]; then
    if [ -d Content/Banks/D50 ]; then
        echo "Content/d50+.db missing; building from Content/Banks/D50..."
        python3 tools/build_db_d50.py Content/Banks/D50 Content/d50+.db
    fi
fi
[ -f Content/d50+.db ] || {
    echo "missing Content/d50+.db; put banks in Content/Banks/D50 and run tools/build_db_d50.py" >&2
    exit 1
}

python3 -I "$MV/tools/gen_vst.py" vst/vst.json
if [ -d "$ROOT/skins/MockbaMod - VST - D-50+" ]; then
    SKIN="$ROOT/skins/MockbaMod - VST - D-50+"
else
    SKIN="$(find vst/build/skin -maxdepth 1 -mindepth 1 -type d | head -1)"
fi
tools/build_zig.sh "$MV" "$ARCH"
[ -f "$SO" ] || { echo "missing $SO after build"; exit 1; }

OUT="dist/$ARCH"
rm -rf "$OUT"
mkdir -p "$OUT"
python3 -I "$MV/tools/release.py" \
    --so "$SO" \
    --skin "$SKIN" \
    --entry vst/build/pluginlist-entry.xml \
    --version "$VER" \
    --extra Content/d50+.db:Content/d50+.db \
    --extra keywords.conf:keywords.conf \
    --extra build.txt:build.txt \
    --extra d50+.conf:d50+.conf \
    --extra plugin.json:plugin.json \
    --extra docs/user-manual.pdf:User-Manual.pdf \
    --extra packaging/ROMs:Content/ROMs \
    --extra packaging/SOURCE.txt:SOURCE.txt \
    --user-data Content/ROMs \
    --repo intelliriffer/DEE50-Plus-Public \
    --license GPL-3.0-or-later \
    --license-file LICENSE \
    -o "$OUT"

# Keep the complete unpacked device folder beside the zip, as M-One+ does.
ZIP="$(find "$OUT" -maxdepth 1 -name "*-mpc-$ARCH.zip" | head -1)"
[ -n "$ZIP" ] || { echo "release.py produced no zip"; exit 1; }
unzip -q -o "$ZIP" -d "$OUT"
echo "$ZIP"

# Post-build hook: if the project provides autorun_last.sh, refresh the Skin
# Studio skins in the packaged dist copies automatically.
if [ -f ./autorun_last.sh ]; then
    sh ./autorun_last.sh
fi
