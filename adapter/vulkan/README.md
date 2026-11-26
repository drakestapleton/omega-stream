# Zero-Copy GPU Capture, Scale & NV12/P010 Design (`adapter/vulkan`)

`omega-stream` eliminates OBS/Chromium PCIe readback stalls ("capture -> host RAM -> color convert -> re-upload to GPU encoder") by keeping every video frame resident in GPU VRAM / unified memory from capture or decode all the way into the hardware video encoder.

## End-to-End Zero-Copy Dataflow

```
  [Game Swapchain / KMS-DRM / NVDEC / VA-API Surface]
                │  (DMA-BUF fd / opaque Vulkan VkImage — 0 CPU copies)
                ▼
  [Vulkan GLCompute Shader (emitted by omega-spirv)]
    • 2x Box / Lanczos Downscale (4K -> 1080p, 1440p -> 720p)
    • Fused 2x2 BT.709 RGBA8 -> NV12 (8-bit SDR)
    • Fused 2x2 BT.2020 RGBA8 -> P010 (10-bit HDR10, MSB-aligned << 6)
    • Per-16x16 Block Spatial Variance AQ map + Luma SAD scene-cut reduction
                │  (VK_EXT_external_memory_dma_buf / VK_KHR_external_semaphore_fd)
                ▼
  [Hardware Video Encoder Engine(s)]
    • NVIDIA Dual/Triple NVENC (RTX 40/50 Split-Frame Encoding)
    • Intel QSV HyperEncode / Xe3 Media Engine (VA-API / oneVPL)
    • AMD VCN 4/5 Dual-Instance Media Engine (VA-API / AMF)
    • Apple Media Engine (VideoToolbox IOSurface)
                │  (Encoded Annex-B / AV1 OBU bitstreams only — ~10–85 Mbps vs 12 Gbps raw 4K60!)
                ▼
  [om/replay_ring.om] Zero-Heap 64-Slot Circular Ring + FLV / MPEG-TS Framer
```

## Contract & Policy Coupling with `om/stream_unit.om` & `om/render_fast.om`

1. **Bit-Exact Reference Oracle (`om/stream_unit.om`):**
   - The pure seeded OM-2 CPU kernels (`stream_rgba_to_nv12_bt709`, `stream_rgba_to_p010_bt2020`, `stream_box_downscale_2x`, `stream_aq_spatial_variance`, `stream_luma_sad_scene_cut`) define the **exact integer fixed-point specification** that the `omega-spirv` `GLCompute` shaders must match bit-for-bit (0-ULP integer drift).
   - Fixed-point constants are strictly integer shifts (`>> 8`, `>> 2`, `<< 6`) with unsigned bias (`32896` for 8-bit chroma, `131200` for 10-bit chroma) so Vulkan SPIR-V `OpIMul` / `OpShiftRightLogical` produces identical bytes on NVIDIA, AMD, Intel, and Apple GPUs.

2. **Strict Zero-Copy Verification (`om/render_fast.om`):**
   - `rf_verify_zero_copy(pipe_flags, strict_mode=1)` refuses any pipeline exhibiting PCIe host-bounce readback (`bit 3`, returning `1 = REFUSED_PCIE_BOUNCE`) or missing DMA-BUF handoff (`bit 2 == 0`, returning `2 = REFUSED_NO_DMABUF`).
   - On 4K60 RGBA8 (`3840 * 2160 * 4 * 60 = 1.99 GB/s` per direction), eliminating a single CPU readback + re-upload saves **~4.0 GB/s of PCIe bandwidth** and prevents game render-queue stalls.

3. **Zero-OOM VRAM Admission (`stream_vram_admit`):**
   - Before allocating capture ring surfaces, `GLCompute` scratch images, or encoder DPB frames, the Vulkan adapter calls `obs_omega_vram_admit()` via `libobs_omega.so`.
   - Enforces a hard encoder reserve (`>= 384 MB` on `> 4 GB` GPUs, `>= 256 MB` on `<= 4 GB` GPUs) plus a `>= 10%` game headroom safety margin so OBS/overlays can never push the game into PCIe system-RAM thrashing.

4. **Multi-Engine Closed-GOP Parallel YouTube Rendering:**
   - For VOD rendering (`YouTube 4K60 SDR 68 Mbps`, `4K60 HDR10 85 Mbps`, `1440p60 24 Mbps`), `rf_split_and_dispatch()` partitions the timeline at Luma-SAD scene cuts (or exact `fps/2 = 30`-frame closed-GOP boundaries) and schedules independent chunks across all physical hardware encoder engines simultaneously, then concatenates the resulting bitstreams with `-c copy` (zero re-encode).

## Hardware Qualification Status

- Pure OM-2 integer pixel kernels, ABI v2 `libobs_omega.so`, parallel closed-GOP dispatcher, AQ/Arboris/VBV rate control, and zero-copy policy verification: **PASS (Native x86-64 + AArch64 deterministic compile)**.
- Live Vulkan DMA-BUF + NVENC / VA-API / QSV / AMF silicon execution: **BLOCKED_HARDWARE** on this CPU-only VM (requires physical GPU + DRM render node).
