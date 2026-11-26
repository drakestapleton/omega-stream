# omega-stream

**Zero-bloat, physically fastest video rendering, game capture, and best-possible bitrate optimizer for YouTube creators and live streamers — built in pure seeded Omega (OM-2).**

`omega-stream` eliminates OBS/Streamlabs/Chromium bloat, PCIe readback stalls, VRAM oversubscription, dropped encoder frames, dark-scene macroblocking, and game FPS collapse while streaming or rendering high-bitrate YouTube masters.

---

## Why `omega-stream`?

| Creator Pain Point | What OBS / Streamlabs / Default NLEs Do | What `omega-stream` Does |
|---|---|---|
| **Slow YouTube 4K60 Rendering** | Single-engine serial encode + CPU readback/scale bounces | **Parallel Scene-Cut Closed-GOP Chunked Render Dispatcher** (`om/render_fast.om`) splits timelines at Luma-SAD scene cuts across all hardware encoders (Dual NVENC RTX 40/50 Split-Frame, Intel QSV HyperEncode / Xe3, AMD VCN 4/5, Apple Media Engine) + lossless `-c copy` concat |
| **YouTube Compression Smearing / AVC1 Downgrade** | Uploads 1080p60 at low bitrate -> YouTube serves blurry `avc1` | **Exact Platform Mastering Profiles** (`om/bitrate_opt.om`): 4K60 SDR (68 Mbps), 4K60 10-bit HDR10 P010 (85 Mbps), and the **1440p60 24 Mbps upscale profile** that forces YouTube's VP9/AV1 transcode tier, with closed GOP = `fps/2`, 2 B-frames, BT.709/BT.2020 tags, and `+faststart` |
| **Dark-Scene Banding & Twitch Frame Drops** | Flat QP across dark shadows + VBV spikes underflowing ingest | **Perceptual 16×16 Spatial-Variance AQ** (`stream_aq_spatial_variance`, `-6` QP boost on dark gradients) + **Online Arboris Lookahead** (`stream_arboris_bitrate`) + **Strict VBV/HRD Leaky-Bucket Guard** (`bo_verify_vbv_hrd`, 0 underflows) |
| **Game FPS Collapse While Streaming** | OBS + Chromium browser sources compete on V-Cache / P-cores | **Disjoint CPU Topology Isolation** (`om/streamer_sched.om`): AMD Ryzen X3D (`Game -> CCD0 V-Cache`, `OBS/Encoder -> CCD1`), Intel Hybrid (`Game -> P-cores`, `OBS/Encoder -> E-cores`), Steam Deck (`<= 1.5 W / <= 256 MB` unified RAM) |
| **VRAM OOM & PCIe Thrashing** | Browser overlays silently push VRAM past 100% | **Hard Zero-OOM VRAM Admission Controller** (`stream_vram_admit`): enforces hard encoder reserve + 10% game safety margin, refuses oversubscription with Trap 9 (`REQUIRES`) or explicit verdict code |
| **Instant-Replay Allocator Stutters** | Heap allocations / GC pauses drop encoder frames | **Zero-Heap 64-Slot Circular Replay Ring** (`om/replay_ring.om`) + deterministic **FLV** & **MPEG-TS 188-byte** packet framers |

---

## Architecture & Modules

- **`OMEGA_CORE.lock`**: Pins `omega-mv` commit `5132074dcc8a4a55e7acaa06be9d9b8698ead402`, seeded compiler `omc` SHA-256 `85b84c6de85083e4d9d2368015c1ddcab3d863aada922be0e63d774dddf23134`, and `OMEGA_ABI_2.0`.
- **`bridge/native.om`**: Pinned ABI v2 native binding generator copied verbatim from `omega-mv`.
- **`om/stream_unit.om`** (Pure seeded OM-2 function-mode ABI v2 unit — 8 exported kernels):
  1. `stream_rgba_to_nv12_bt709`: Single-pass tiled 2×2 chroma-fused fixed-point ITU-R BT.709 Studio Swing `RGBA8 -> NV12` (zero heap, zero float division, zero UB, contract-verified even dimensions & exact buffer sizes).
  2. `stream_rgba_to_p010_bt2020`: Single-pass tiled 2×2 chroma-fused 10-bit ITU-R BT.2020 HDR `RGBA8 -> P010` (`val10 << 6` MSB-aligned `ushort` planes for YouTube 10-bit HDR10 AV1/HEVC/VP9).
  3. `stream_box_downscale_2x`: Exact rounded 2× box downscaler (`4K -> 1080p`, `1440p -> 720p`) over `RGBA8`.
  4. `stream_luma_sad_scene_cut`: Zero-allocation Luma SAD temporal motion meter & scene-cut detector.
  5. `stream_aq_spatial_variance`: 16×16 macroblock spatial-variance Adaptive Quantization emitting signed `int8` QP delta offsets (`-6 .. +5`) to eliminate dark-scene banding and preserve HUD/text sharpness.
  6. `stream_arboris_bitrate`: Online Arboris scene-complexity & motion lookahead predictor with VBV credit tracking, scene-cut IDR keyframe hints, and bounded QP floor/ceiling.
  7. `stream_vram_admit`: Hard zero-OOM VRAM & encoder-reserve admission controller (Trap 9 strict refusal + query verdict codes `0..3`).
  8. `stream_psnr_mse_receipt`: Deterministic integer MSE / PSNR-proxy (centi-dB) quality receipt generator.
- **`om/render_fast.om`**: Parallel scene-cut closed-GOP chunked render dispatcher (1..8 hardware encoder engines, greedy makespan balancing, zero-reencode concat verification) + strict zero-copy GPU pipeline verifier (refuses PCIe CPU bounce copies).
- **`om/bitrate_opt.om`**: Exact mastering profiles (`YT_4K60_SDR`, `YT_4K60_HDR10`, `YT_1440P60_UPSCALE`, `YT_1080P60_SDR`, `TWITCH_ENHANCED`, `YT_LIVE_4K60`) + strict VBV/HRD leaky-bucket verifier + bits-per-pixel receipts.
- **`om/replay_ring.om`**: Zero-heap 64-slot circular instant-replay ring + GOP-aligned IDR keyframe clip extractor + deterministic FLV video tag & 188-byte MPEG-TS packet framers.
- **`om/streamer_sched.om`**: Disjoint CPU topology isolator (AMD X3D, Intel Hybrid, Steam Deck, Workstation/DGX Spark) + paired A/B stream-while-gaming `p50`/`p99`/`p99.9` frametime comparator.
- **`om/omega_stream_main.om`**: Standalone CLI (`omega-stream probe|plan|render-plan|replay-test|bench-nv12|bitrate-check|gate`) compiling deterministically for BOTH AArch64 and `target x86linux`.
- **`adapter/obs/`**: Drop-in ABI v2 shared library (`libobs_omega.so` via `obs_omega_plugin.h` / `obs_omega_plugin.c`) with fail-closed `omega2_ident_stream_unit()` verification + comprehensive native C parity & negative-control test harness (`test_stream_parity.c`).
- **`adapter/ffmpeg/omega-yt-render.sh`**: Zero-bloat creator CLI helper generating optimal NVENC / QSV / VA-API / AMF FFmpeg render & live-streaming plans directly from `omega-stream`.
- **`adapter/vulkan/README.md`**: Zero-copy GPU capture/scale/NV12/P010 design connecting `omega-stream` to `omega-spirv` (`GLCompute`) + DMA-BUF hardware encoder handles.

---

## Quick Start & Verification

```bash
# Run the full fail-closed verification gate (auto-detects x86_64 vs aarch64):
sh gate.sh

# Run standalone native CLI commands directly after gate.sh:
./build/omega-stream probe
./build/omega-stream plan
./build/omega-stream render-plan
./build/omega-stream replay-test
./build/omega-stream bench-nv12
./build/omega-stream bitrate-check
./build/omega-stream gate

# Generate a YouTube 4K60 SDR/HDR10 or Twitch Live hardware-encoder render plan:
sh adapter/ffmpeg/omega-yt-render.sh --dry-run --profile yt-4k60-hdr --encoder nvenc --chunks 2 input.mkv yt_4k60_hdr10.mp4
sh adapter/ffmpeg/omega-yt-render.sh --dry-run --profile yt-1440p60 --encoder qsv --chunks 2 game_1080p.mkv yt_1440p60_vp9.mp4
sh adapter/ffmpeg/omega-yt-render.sh --dry-run --profile twitch-live --encoder nvenc live_in rtmp://live.twitch.tv/app/KEY
```

---

## Honest Qualification Status

| Component | Verdict | Notes |
|---|---|---|
| `omc` SHA-256 Pin Verification (`OMEGA_CORE.lock`) | **PASS** | Fail-closed check against `85b84c6de...` |
| 2× Deterministic Builds (`omega-stream` CLI & `stream_unit.om`) | **PASS** | Bit-identical on BOTH AArch64 and `target x86linux` |
| Native `x86_64` ABI v2 `libobs_omega.so` & C Parity Suite | **PASS** | All 8 exports verified bit-exact vs C reference + Trap 9 / out-atomicity / `BAD_ARG=32` negative controls |
| Native `x86_64` BT.709 NV12 & 10-bit BT.2020 P010 Throughput Bench | **PASS** | Measured natively with `monons` monotonic clock |
| Parallel Closed-GOP Scene-Cut Dispatcher & Zero-Copy Policy | **PASS** | 1/2/4-engine makespan, lossless concat invariant, PCIe bounce refusal verified |
| Perceptual 16×16 AQ, Arboris Lookahead, Strict VBV/HRD & MSE/PSNR | **PASS** | Positive compliance + VBV underflow & starved budget negative controls verified |
| Zero-Heap 64-Slot Replay Ring & FLV / MPEG-TS Framers | **PASS** | Wraparound overwrite, GOP-aligned clip extraction, `0x47` TS sync & FLV tag lengths verified |
| Live Vulkan DMA-BUF + Physical NVENC / QSV / VA-API / AMF Silicon | **BLOCKED_HARDWARE** | Requires physical GPU + DRM render node (not present on CPU-only CI VM) |

## License

Apache License 2.0 — see [`LICENSE`](LICENSE).
