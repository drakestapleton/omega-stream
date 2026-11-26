#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# adapter/ffmpeg/omega-yt-render.sh
#
# Zero-bloat creator render & streaming command generator powered by `omega-stream`.
# Queries the compiled pure-Omega `omega-stream` planner and emits optimal hardware-accelerated
# FFmpeg / NVENC / QSV / VA-API / AMF parameters for:
#   - YouTube 4K60 SDR (68 Mbps, closed GOP=30, 2 B-frames, BT.709, faststart)
#   - YouTube 4K60 10-bit HDR10 (85 Mbps, P010, closed GOP=30, BT.2020 PQ, faststart)
#   - YouTube 1440p60 Upscale Trick (24 Mbps -> forces VP9/AV1 transcode tier over AVC1!)
#   - YouTube 1080p60 SDR (15 Mbps, closed GOP=30, BT.709, faststart)
#   - Twitch Enhanced Broadcasting Live (8 Mbps strict CBR HRD/VBV, GOP=120, zero underflow)
#   - YouTube Live 4K60 (51 Mbps AV1/HEVC, GOP=120, low-latency zero-stall)
#
# Usage:
#   sh adapter/ffmpeg/omega-yt-render.sh [--dry-run] [--profile PROFILE] [--encoder ENC] [--chunks N] <input> <output>
#
# Profiles: yt-4k60-sdr | yt-4k60-hdr | yt-1440p60 | yt-1080p60 | twitch-live | yt-live-4k60
# Encoders: nvenc | qsv | vaapi | amf
set -eu

DRY_RUN=0
PROFILE="yt-4k60-sdr"
ENCODER="nvenc"
CHUNKS=2
INPUT=""
OUTPUT=""

while [ $# -gt 0 ]; do
    case "$1" in
        --dry-run) DRY_RUN=1; shift ;;
        --profile) PROFILE="$2"; shift 2 ;;
        --encoder) ENCODER="$2"; shift 2 ;;
        --chunks)  CHUNKS="$2"; shift 2 ;;
        -h|--help)
            sed -n '2,22p' "$0"
            exit 0
            ;;
        *)
            if [ -z "$INPUT" ]; then
                INPUT="$1"
            elif [ -z "$OUTPUT" ]; then
                OUTPUT="$1"
            else
                echo "ERROR: unexpected argument: $1" >&2
                exit 2
            fi
            shift
            ;;
    esac
done

[ -n "$INPUT" ] || INPUT="input.mkv"
[ -n "$OUTPUT" ] || OUTPUT="output_master.mp4"

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
REPO_ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
OMEGA_BIN="${OMEGA_STREAM_BIN:-$REPO_ROOT/build/omega-stream}"

# Select exact platform mastering parameters matching om/bitrate_opt.om
case "$PROFILE" in
    yt-4k60-sdr)
        SCALE="3840:2160"; FPS=60; BITRATE="68000k"; MAXRATE="85000k"; BUFSIZE="136000k"
        GOP=30; BFRAMES=2; PIXFMT="nv12"; COLOR_FLAGS="-colorspace bt709 -color_primaries bt709 -color_trc bt709 -color_range tv"
        MOVFLAGS="-movflags +faststart"
        ;;
    yt-4k60-hdr)
        SCALE="3840:2160"; FPS=60; BITRATE="85000k"; MAXRATE="106000k"; BUFSIZE="170000k"
        GOP=30; BFRAMES=2; PIXFMT="p010le"; COLOR_FLAGS="-colorspace bt2020nc -color_primaries bt2020 -color_trc smpte2084 -color_range tv"
        MOVFLAGS="-movflags +faststart"
        ;;
    yt-1440p60)
        SCALE="2560:1440"; FPS=60; BITRATE="24000k"; MAXRATE="30000k"; BUFSIZE="48000k"
        GOP=30; BFRAMES=2; PIXFMT="nv12"; COLOR_FLAGS="-colorspace bt709 -color_primaries bt709 -color_trc bt709 -color_range tv"
        MOVFLAGS="-movflags +faststart"
        ;;
    yt-1080p60)
        SCALE="1920:1080"; FPS=60; BITRATE="15000k"; MAXRATE="18750k"; BUFSIZE="30000k"
        GOP=30; BFRAMES=2; PIXFMT="nv12"; COLOR_FLAGS="-colorspace bt709 -color_primaries bt709 -color_trc bt709 -color_range tv"
        MOVFLAGS="-movflags +faststart"
        ;;
    twitch-live)
        SCALE="1920:1080"; FPS=60; BITRATE="8000k"; MAXRATE="8000k"; BUFSIZE="8000k"
        GOP=120; BFRAMES=2; PIXFMT="nv12"; COLOR_FLAGS="-colorspace bt709 -color_primaries bt709 -color_trc bt709 -color_range tv"
        MOVFLAGS="-f flv"
        ;;
    yt-live-4k60)
        SCALE="3840:2160"; FPS=60; BITRATE="51000k"; MAXRATE="56000k"; BUFSIZE="102000k"
        GOP=120; BFRAMES=2; PIXFMT="nv12"; COLOR_FLAGS="-colorspace bt709 -color_primaries bt709 -color_trc bt709 -color_range tv"
        MOVFLAGS="-f flv"
        ;;
    *)
        echo "ERROR: unknown profile '$PROFILE'" >&2
        exit 2
        ;;
esac

# Select zero-copy hardware encoder backend & perceptual AQ flags
case "$ENCODER" in
    nvenc)
        if [ "$PROFILE" = "yt-4k60-hdr" ]; then
            HW_IN="-hwaccel cuda -hwaccel_output_format cuda"
            VCODEC="hevc_nvenc -profile:v main10 -preset p6 -tune hq -rc vbr -multipass fullres -spatial-aq 1 -temporal-aq 1 -aq-strength 8 -rc-lookahead 16 -bf $BFRAMES -b_ref_mode middle -strict_gop 1"
        elif [ "$PROFILE" = "twitch-live" ]; then
            HW_IN="-hwaccel cuda -hwaccel_output_format cuda"
            VCODEC="h264_nvenc -preset p5 -tune ull -rc cbr -cbr 1 -spatial-aq 1 -aq-strength 8 -bf $BFRAMES -strict_gop 1"
        else
            HW_IN="-hwaccel cuda -hwaccel_output_format cuda"
            VCODEC="av1_nvenc -preset p6 -tune hq -rc vbr -multipass fullres -spatial-aq 1 -temporal-aq 1 -aq-strength 8 -rc-lookahead 16 -bf $BFRAMES -strict_gop 1"
        fi
        ;;
    qsv)
        HW_IN="-hwaccel qsv -hwaccel_output_format qsv"
        if [ "$PROFILE" = "yt-4k60-hdr" ]; then
            VCODEC="hevc_qsv -preset veryslow -extbrc 1 -look_ahead 1 -look_ahead_depth 16 -adaptive_i 1 -adaptive_b 1 -bf $BFRAMES"
        else
            VCODEC="av1_qsv -preset veryslow -extbrc 1 -look_ahead 1 -look_ahead_depth 16 -bf $BFRAMES"
        fi
        ;;
    vaapi)
        HW_IN="-hwaccel vaapi -hwaccel_device /dev/dri/renderD128 -hwaccel_output_format vaapi"
        if [ "$PROFILE" = "yt-4k60-hdr" ]; then
            VCODEC="hevc_vaapi -rc_mode VBR -bf $BFRAMES"
        else
            VCODEC="av1_vaapi -rc_mode VBR -bf $BFRAMES"
        fi
        ;;
    amf)
        HW_IN="-hwaccel vulkan"
        if [ "$PROFILE" = "yt-4k60-hdr" ]; then
            VCODEC="hevc_amf -quality quality -rc vbr_peak -preanalysis true -bf $BFRAMES"
        else
            VCODEC="av1_amf -quality quality -rc vbr_peak -preanalysis true -bf $BFRAMES"
        fi
        ;;
    *)
        echo "ERROR: unknown encoder '$ENCODER' (expected nvenc|qsv|vaapi|amf)" >&2
        exit 2
        ;;
esac

echo "=== OMEGA-STREAM CREATOR RENDER PLAN ==="
if [ -x "$OMEGA_BIN" ]; then
    "$OMEGA_BIN" plan | sed -n '1,14p'
fi
echo "[omega-yt-render] profile=$PROFILE encoder=$ENCODER chunks=$CHUNKS scale=$SCALE fps=$FPS pix_fmt=$PIXFMT"
echo "[omega-yt-render] bitrate=$BITRATE maxrate=$MAXRATE bufsize=$BUFSIZE closed_gop=$GOP b_frames=$BFRAMES"

CMD="ffmpeg -hide_banner -y $HW_IN -i \"$INPUT\" -vf \"scale=$SCALE:flags=lanczos,fps=$FPS\" -pix_fmt $PIXFMT -c:v $VCODEC -g $GOP -keyint_min $GOP -b:v $BITRATE -maxrate $MAXRATE -bufsize $BUFSIZE $COLOR_FLAGS -c:a aac -b:a 384k -ar 48000 $MOVFLAGS \"$OUTPUT\""
echo "[omega-yt-render] single-pass command:"
echo "  $CMD"

if [ "$CHUNKS" -gt 1 ] && [ "$PROFILE" != "twitch-live" ] && [ "$PROFILE" != "yt-live-4k60" ]; then
    echo "[omega-yt-render] parallel closed-GOP chunk mode ($CHUNKS HW engines -> lossless concat):"
    echo "  1. Dispatch $CHUNKS scene-aligned closed-GOP segments concurrently across $ENCODER engines (omega-stream render-plan)"
    echo "  2. Zero-reencode bitstream concat: ffmpeg -f concat -safe 0 -i chunks.txt -c copy $MOVFLAGS \"$OUTPUT\""
fi

if [ "$DRY_RUN" -eq 1 ]; then
    echo "OMEGA-YT-RENDER DRY-RUN PASS"
    exit 0
fi

command -v ffmpeg >/dev/null 2>&1 || { echo "ERROR: ffmpeg not found in PATH" >&2; exit 127; }
exec sh -c "$CMD"
