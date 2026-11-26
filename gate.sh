#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# gate.sh: Fail-closed verification gate for drakestapleton/omega-stream.
# Auto-detects host arch (x86_64 vs aarch64), verifies pinned omc SHA-256 against
# OMEGA_CORE.lock, proves 2x deterministic compilation for BOTH AArch64 and
# x86_64 (target x86linux), builds libobs_omega.so over ABI v2, executes all
# native CLI & C parity / negative-control suites, and prints OMEGA-STREAM GATE PASS.
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
LOCK_FILE="$SCRIPT_DIR/OMEGA_CORE.lock"
[ -r "$LOCK_FILE" ] || { echo "FAIL: missing $LOCK_FILE" >&2; exit 2; }

OMC_PIN=$(awk -F= '/^OMC_SHA256=/{print $2}' "$LOCK_FILE")
[ -n "$OMC_PIN" ] || { echo "FAIL: OMC_SHA256 missing in $LOCK_FILE" >&2; exit 2; }

OMC_BIN="${OMEGA_OMC:-$SCRIPT_DIR/../omega-mv/seed/out/omc}"
[ -x "$OMC_BIN" ] || { echo "FAIL: missing executable omc at $OMC_BIN (set OMEGA_OMC)" >&2; exit 3; }

GOT_PIN=$(sha256sum "$OMC_BIN" | awk '{print $1}')
if [ "$GOT_PIN" != "$OMC_PIN" ]; then
    echo "FAIL: omc SHA-256 mismatch: got=$GOT_PIN expected=$OMC_PIN" >&2
    exit 69
fi

HOST_ARCH=$(uname -m)
case "$HOST_ARCH" in
    x86_64)
        command -v qemu-aarch64-static >/dev/null 2>&1 || {
            echo "FAIL: qemu-aarch64-static required on x86_64 to run AArch64 seed/out/omc" >&2
            exit 2
        }
        OMC_RUN="qemu-aarch64-static $OMC_BIN"
        NATIVE_MODE_ARG="x86linux"
        HOST_IS_X86=1
        ;;
    aarch64|arm64)
        OMC_RUN="$OMC_BIN"
        NATIVE_MODE_ARG=""
        HOST_IS_X86=0
        ;;
    *)
        echo "FAIL: unsupported host architecture: $HOST_ARCH" >&2
        exit 2
        ;;
esac

BUILD="$SCRIPT_DIR/build"
rm -rf "$BUILD"
mkdir -p "$BUILD/gen"

echo "[gate] host_arch=$HOST_ARCH omc_pin=$GOT_PIN"

# 1. Compose standalone omega-stream CLI source & compile 2x deterministically for BOTH AArch64 and x86linux
{
    sed 's/^export fn /fn /' "$SCRIPT_DIR/om/stream_unit.om"
    cat "$SCRIPT_DIR/om/render_fast.om" \
        "$SCRIPT_DIR/om/bitrate_opt.om" \
        "$SCRIPT_DIR/om/replay_ring.om" \
        "$SCRIPT_DIR/om/streamer_sched.om" \
        "$SCRIPT_DIR/om/omega_stream_main.om"
} > "$BUILD/omega_stream_cli.om"

$OMC_RUN < "$BUILD/omega_stream_cli.om" > "$BUILD/omega-stream.a64.1"
$OMC_RUN < "$BUILD/omega_stream_cli.om" > "$BUILD/omega-stream.a64.2"
cmp -s "$BUILD/omega-stream.a64.1" "$BUILD/omega-stream.a64.2" || {
    echo "FAIL: omega-stream AArch64 CLI build nondeterministic" >&2; exit 1
}
mv "$BUILD/omega-stream.a64.1" "$BUILD/omega-stream.a64"
rm -f "$BUILD/omega-stream.a64.2"
chmod 755 "$BUILD/omega-stream.a64"

{ printf 'target x86linux\n'; cat "$BUILD/omega_stream_cli.om"; } > "$BUILD/omega_stream_cli.x86.om"
$OMC_RUN < "$BUILD/omega_stream_cli.x86.om" > "$BUILD/omega-stream.x86.1"
$OMC_RUN < "$BUILD/omega_stream_cli.x86.om" > "$BUILD/omega-stream.x86.2"
cmp -s "$BUILD/omega-stream.x86.1" "$BUILD/omega-stream.x86.2" || {
    echo "FAIL: omega-stream x86linux CLI build nondeterministic" >&2; exit 1
}
mv "$BUILD/omega-stream.x86.1" "$BUILD/omega-stream.x86"
rm -f "$BUILD/omega-stream.x86.2"
chmod 755 "$BUILD/omega-stream.x86"

CLI_A64_SHA=$(sha256sum "$BUILD/omega-stream.a64" | awk '{print $1}')
CLI_X86_SHA=$(sha256sum "$BUILD/omega-stream.x86" | awk '{print $1}')
echo "[gate] omega-stream CLI 2x deterministic PASS (a64=$CLI_A64_SHA x86=$CLI_X86_SHA)"

if [ "$HOST_IS_X86" -eq 1 ]; then
    cp "$BUILD/omega-stream.x86" "$BUILD/omega-stream"
else
    cp "$BUILD/omega-stream.a64" "$BUILD/omega-stream"
fi
chmod 755 "$BUILD/omega-stream"

# 2. Run native omega-stream CLI subcommands
echo "[gate] running native omega-stream CLI subcommands ($HOST_ARCH)..."
"$BUILD/omega-stream" probe
"$BUILD/omega-stream" plan
"$BUILD/omega-stream" render-plan
"$BUILD/omega-stream" replay-test
"$BUILD/omega-stream" bench-nv12
"$BUILD/omega-stream" bitrate-check
"$BUILD/omega-stream" gate

# 3. Compile om/stream_unit.om (function-mode OM-2 ABI v2) 2x deterministically for BOTH AArch64 and x86linux
$OMC_RUN < "$SCRIPT_DIR/om/stream_unit.om" > "$BUILD/stream_unit.a64.bin.1"
$OMC_RUN < "$SCRIPT_DIR/om/stream_unit.om" > "$BUILD/stream_unit.a64.bin.2"
cmp -s "$BUILD/stream_unit.a64.bin.1" "$BUILD/stream_unit.a64.bin.2" || {
    echo "FAIL: stream_unit.om AArch64 build nondeterministic" >&2; exit 1
}
mv "$BUILD/stream_unit.a64.bin.1" "$BUILD/stream_unit.a64.bin"
rm -f "$BUILD/stream_unit.a64.bin.2"

{ printf 'target x86linux\n'; cat "$SCRIPT_DIR/om/stream_unit.om"; } > "$BUILD/stream_unit.x86.om"
$OMC_RUN < "$BUILD/stream_unit.x86.om" > "$BUILD/stream_unit.x86.bin.1"
$OMC_RUN < "$BUILD/stream_unit.x86.om" > "$BUILD/stream_unit.x86.bin.2"
cmp -s "$BUILD/stream_unit.x86.bin.1" "$BUILD/stream_unit.x86.bin.2" || {
    echo "FAIL: stream_unit.om x86linux build nondeterministic" >&2; exit 1
}
mv "$BUILD/stream_unit.x86.bin.1" "$BUILD/stream_unit.x86.bin"
rm -f "$BUILD/stream_unit.x86.bin.2"

SU_A64_SHA=$(sha256sum "$BUILD/stream_unit.a64.bin" | awk '{print $1}')
SU_X86_SHA=$(sha256sum "$BUILD/stream_unit.x86.bin" | awk '{print $1}')
echo "[gate] stream_unit.om 2x deterministic PASS (a64=$SU_A64_SHA x86=$SU_X86_SHA)"

# 4. Compile bridge/native.om 2x deterministically and emit ABI v2 bindings for host arch
if [ "$HOST_IS_X86" -eq 1 ]; then
    { printf 'target x86linux\n'; cat "$SCRIPT_DIR/bridge/native.om"; } > "$BUILD/native.host.om"
    HOST_UNIT_BIN="$BUILD/stream_unit.x86.bin"
else
    cp "$SCRIPT_DIR/bridge/native.om" "$BUILD/native.host.om"
    HOST_UNIT_BIN="$BUILD/stream_unit.a64.bin"
fi

$OMC_RUN < "$BUILD/native.host.om" > "$BUILD/native.1"
$OMC_RUN < "$BUILD/native.host.om" > "$BUILD/native.2"
cmp -s "$BUILD/native.1" "$BUILD/native.2" || {
    echo "FAIL: bridge/native.om build nondeterministic" >&2; exit 1
}
mv "$BUILD/native.1" "$BUILD/native"
rm -f "$BUILD/native.2"
chmod 755 "$BUILD/native"

CODE_LEN=$(wc -c < "$HOST_UNIT_BIN" | tr -d ' ')
CODE_LEN_8=$(printf '%08d' "$CODE_LEN")
{
    cat "$SCRIPT_DIR/om/stream_unit.om"
    printf '\000%s' "$CODE_LEN_8"
    cat "$HOST_UNIT_BIN"
    printf 'omega-unit stream_unit %s\n' "$OMC_PIN"
} > "$BUILD/unit.frame"

if [ -n "$NATIVE_MODE_ARG" ]; then
    "$BUILD/native" c "$NATIVE_MODE_ARG" < "$BUILD/unit.frame" > "$BUILD/gen/omega_stream_native.c"
    "$BUILD/native" h "$NATIVE_MODE_ARG" < "$BUILD/unit.frame" > "$BUILD/gen/omega_stream_native.h"
    "$BUILD/native" ident "$NATIVE_MODE_ARG" < "$BUILD/unit.frame" > "$BUILD/gen/omega_stream_native.ident"
else
    "$BUILD/native" c < "$BUILD/unit.frame" > "$BUILD/gen/omega_stream_native.c"
    "$BUILD/native" h < "$BUILD/unit.frame" > "$BUILD/gen/omega_stream_native.h"
    "$BUILD/native" ident < "$BUILD/unit.frame" > "$BUILD/gen/omega_stream_native.ident"
fi
echo "[gate] ABI v2 ident: $(cat "$BUILD/gen/omega_stream_native.ident")"

# 5. Build libobs_omega.so and execute native C parity & negative-control harness
gcc -std=c11 -O2 -Wall -Wextra -Werror -fPIC \
    -I"$BUILD/gen" -I"$SCRIPT_DIR/adapter/obs" \
    -c "$BUILD/gen/omega_stream_native.c" -o "$BUILD/gen/omega_stream_native.o"

gcc -std=c11 -O2 -Wall -Wextra -Werror -fPIC \
    -I"$BUILD/gen" -I"$SCRIPT_DIR/adapter/obs" \
    -c "$SCRIPT_DIR/adapter/obs/obs_omega_plugin.c" -o "$BUILD/gen/obs_omega_plugin.o"

gcc -std=c11 -O2 -Wall -Wextra -Werror -shared -fPIC \
    "$BUILD/gen/omega_stream_native.o" "$BUILD/gen/obs_omega_plugin.o" \
    -o "$BUILD/libobs_omega.so" -lpthread

gcc -std=c11 -O2 -Wall -Wextra -Werror \
    -I"$BUILD/gen" -I"$SCRIPT_DIR/adapter/obs" \
    "$SCRIPT_DIR/adapter/obs/test_stream_parity.c" \
    -L"$BUILD" -Wl,-rpath,"$BUILD" -lobs_omega -lpthread \
    -o "$BUILD/test_stream_parity"

"$BUILD/test_stream_parity"

# 6. Verify creator FFmpeg/NVENC/QSV/VA-API/AMF render planner dry-runs
echo "[gate] verifying adapter/ffmpeg/omega-yt-render.sh dry-runs..."
OMEGA_STREAM_BIN="$BUILD/omega-stream" sh "$SCRIPT_DIR/adapter/ffmpeg/omega-yt-render.sh" --dry-run --profile yt-4k60-sdr --encoder nvenc --chunks 2 raw_4k60.mkv yt_4k60_sdr.mp4
OMEGA_STREAM_BIN="$BUILD/omega-stream" sh "$SCRIPT_DIR/adapter/ffmpeg/omega-yt-render.sh" --dry-run --profile yt-4k60-hdr --encoder nvenc --chunks 2 raw_hdr.mkv yt_4k60_hdr10.mp4
OMEGA_STREAM_BIN="$BUILD/omega-stream" sh "$SCRIPT_DIR/adapter/ffmpeg/omega-yt-render.sh" --dry-run --profile yt-1440p60 --encoder qsv --chunks 2 raw_1080p.mkv yt_1440p60_vp9.mp4
OMEGA_STREAM_BIN="$BUILD/omega-stream" sh "$SCRIPT_DIR/adapter/ffmpeg/omega-yt-render.sh" --dry-run --profile twitch-live --encoder nvenc --chunks 1 live_in rtmp://live.twitch.tv/app/KEY

echo "OMEGA-STREAM GATE PASS"
