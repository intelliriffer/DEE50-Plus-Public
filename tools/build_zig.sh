#!/usr/bin/env bash
# Cross-compile D-50+ for MPC OS with zig. The data (Content/) is read at
# runtime from the plugin folder, so no ROM/DB data is linked in.
# Needs vst/build/params.h (gen_vst.py) first.
set -euo pipefail

HERE="$(cd "$(dirname "$0")/.." && pwd)"
MV="$(cd "${1:?path to mpc-vst-plugins}" && pwd)"
WHICH="${2:-all}"
ZIG="python3 -m ziglang"
# Filter parity: the chip ceiling was clamping Spacious Sweep's open state
# (plugin centroid ~4.7 kHz vs our ~2.3 kHz); 240 matches the start. The TVF
# inner time scale 1.15 is fitted to the same patch's decay contour.
TVF_SCALE="${D5_TVF_DEPTH_SCALE:-0.50f}"
CUTOFF_CEIL="${D5_CUTOFF_CEILING:-250.0f}"
CUTOFF_MAX="${D5_CUTOFF_MAX:-250.0f}"
TVF_TIME="${D5_TVF_TIME_SCALE:-1.25f}"
LFO_RATE="${D5_LFO_RATE_SCALE:-0.86f}"
PCM_GAIN="${D5_PCM_GAIN:-0.60f}"
SYNTH_GAIN="${D5_SYNTH_GAIN:-0.82f}"

[ -f "$HERE/vst/build/params.h" ] || {
    echo "run: python3 -I vendor/mpc-vst-plugins/tools/gen_vst.py vst/vst.json --params-h"
    exit 1
}

alsa_for_target() {
    local T="$1" ARCH IMAGE PLATFORM LIBDIR
    case "$T" in
        aarch64*) ARCH=aarch64; IMAGE="${D50_ALSA_IMAGE_AARCH64:-mm303:aarch64-audio}"; PLATFORM=linux/arm64; LIBDIR=/usr/lib/aarch64-linux-gnu ;;
        *)        ARCH=armv7;   IMAGE="${D50_ALSA_IMAGE_ARMHF:-mm303:armhf-glibc231-audio}"; PLATFORM=linux/arm/v7; LIBDIR=/usr/lib/arm-linux-gnueabihf ;;
    esac
    local DIR="$HERE/build/alsa/$ARCH"
    if [ ! -f "$DIR/include/alsa/asoundlib.h" ] || [ ! -f "$DIR/libasound.so" ]; then
        docker image inspect "$IMAGE" >/dev/null 2>&1 || {
            echo "missing Docker image $IMAGE (set D50_ALSA_IMAGE_ARMHF/AARCH64 or build it)" >&2
            exit 1
        }
        mkdir -p "$DIR/include"
        docker run --rm --platform "$PLATFORM" -v "$DIR":/out "$IMAGE" bash -c             "cp -a /usr/include/alsa /out/include/ && cp -a $LIBDIR/libasound.so.2.0.0 /out/ && ln -sf libasound.so.2.0.0 /out/libasound.so"
    fi
    ALSA_DIR="$DIR"
}

build() {
    local T="$1" CPU="$2" OUT="$3" O
    mkdir -p "$OUT/obj"
    alsa_for_target "$T"
    local ARCH
    case "$T" in aarch64*) ARCH=aarch64 ;; *) ARCH=armv7 ;; esac
    # -O3 plus the arithmetic-safe subset of fast math: it lets the compiler
    # contract a*b+c into FMA (VFPv4 on Cortex-A17) and stops libm setting
    # errno, without the reassociation/NaN assumptions of -ffast-math.
    local COMMON="-target $T $CPU -O3 -fPIC -fvisibility=hidden"
    COMMON="$COMMON -fno-math-errno -fno-trapping-math -ffp-contract=fast"
    COMMON="$COMMON -I$HERE/vst/build -I$MV/wrapper"
    COMMON="$COMMON -I$HERE/engine/d5/include -I$HERE/build/d5gen -I$HERE/src"
    COMMON="$COMMON -I$HERE/vendor/rtmidi -I$HERE/build/alsa/$ARCH/include"
    COMMON="$COMMON -DD50_HAVE_ALSA=1 -D__LINUX_ALSA__"
    COMMON="$COMMON -DD5_TVF_DEPTH_SCALE=$TVF_SCALE"
    COMMON="$COMMON -DD5_CUTOFF_CEILING=$CUTOFF_CEIL -DD5_CUTOFF_MAX=$CUTOFF_MAX -DD5_TVF_TIME_SCALE=$TVF_TIME -DD5_LFO_RATE_SCALE=$LFO_RATE -DD5_PCM_GAIN=$PCM_GAIN -DD5_SYNTH_GAIN=$SYNTH_GAIN"
    local OBJS=""

    for f in src/d50/d50_plugin.cpp src/d50/d50_midi_in.cpp \
             src/d50/d50_engine.cpp src/d50/d50_rom_decode.cpp \
             src/d5/d5_bridge.cpp src/d5/d5_database.cpp; do
        O="$OUT/obj/$(basename "$f").o"
        $ZIG c++ $COMMON -std=gnu++17 -Wall -Wno-unused-parameter \
            -Wno-missing-field-initializers -c "$HERE/$f" -o "$O"
        OBJS="$OBJS $O"
    done

    O="$OUT/obj/RtMidi.o"
    $ZIG c++ $COMMON -std=gnu++17 -fPIC -w -c \
        "$HERE/vendor/rtmidi/RtMidi.cpp" -o "$O"
    OBJS="$OBJS $O"

    O="$OUT/obj/sqlite3.o"
    if [ ! -f "$O" ] || [ "$HERE/src/db/sqlite3.c" -nt "$O" ]; then
        $ZIG cc $COMMON -std=gnu11 -D_GNU_SOURCE -w -c \
            "$HERE/src/db/sqlite3.c" -o "$O"
    fi
    OBJS="$OBJS $O"

    O="$OUT/obj/vst2_wrap.o"
    $ZIG cc $COMMON -std=gnu11 -D_GNU_SOURCE -w -c \
        "$MV/wrapper/vst2_wrap.c" -o "$O"
    OBJS="$OBJS $O"

    $ZIG c++ -target $T $CPU -shared -fPIC $OBJS -L"$ALSA_DIR" \
        -Wl,--allow-shlib-undefined -lasound -lm -lpthread -ldl \
        -Wl,--no-undefined -Wl,--version-script="$HERE/src/exports.map" -s \
        -o "$OUT/d50+.so"
    echo "$T: $(stat -c %s "$OUT/d50+.so" 2>/dev/null || stat -f %z "$OUT/d50+.so") bytes"
}

# The 32-bit MPC/Force target is Cortex-A17 (ARMv7 + NEON + VFPv4). The
# older cortex-a7 build is still available as `armv7-a7` for the earliest
# devices.
case "$WHICH" in
    armv7|all) build arm-linux-gnueabihf.2.27 "-mcpu=cortex_a17" "$HERE/vst/build" ;;
esac
case "$WHICH" in
    armv7-a17) build arm-linux-gnueabihf.2.27 "-mcpu=cortex_a17" "$HERE/vst/build/a17" ;;
    armv7-a7)  build arm-linux-gnueabihf.2.27 "-mcpu=cortex_a7"  "$HERE/vst/build/a7" ;;
esac
case "$WHICH" in
    aarch64|all) build aarch64-linux-gnu.2.27 "-mcpu=cortex_a53" "$HERE/vst/build/aarch64" ;;
esac
