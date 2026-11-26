/* SPDX-License-Identifier: Apache-2.0
 * adapter/obs/obs_omega_plugin.h
 *
 * Thin drop-in OBS / FFmpeg / GStreamer / VA-API / NVENC C ABI v2 wrapper
 * around the pure seeded OM-2 unit `om/stream_unit.om` (`libobs_omega.so`).
 *
 * Fail-closed identity verification: every entry checks that the embedded
 * OM-2 machine code matches the compiled `OMEGA2_IDENT_stream_unit` digest
 * before dispatching any work.
 */
#ifndef OBS_OMEGA_PLUGIN_H
#define OBS_OMEGA_PLUGIN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Status codes mirror OMEGA ABI v2 directly (0 = OK, 1..14 = OM-2 traps, 32 = BAD_ARG). */
#define OBS_OMEGA_OK            0u
#define OBS_OMEGA_TRAP_REQUIRES 9u
#define OBS_OMEGA_TRAP_ENSURES  10u
#define OBS_OMEGA_BAD_ARG       32u
#define OBS_OMEGA_REENTRY       33u
#define OBS_OMEGA_IDENT_FAIL    255u

/* VRAM admission modes & verdicts */
#define OBS_OMEGA_VRAM_MODE_QUERY       0u
#define OBS_OMEGA_VRAM_MODE_STRICT_TRAP 1u

#define OBS_OMEGA_VRAM_ADMIT_OK         0u
#define OBS_OMEGA_VRAM_REJECT_OVERSUB   1u
#define OBS_OMEGA_VRAM_REJECT_ENC_LOW   2u
#define OBS_OMEGA_VRAM_REJECT_OV_BLOAT  3u

typedef struct obs_omega_arboris_plan {
    uint32_t recommended_kbps;
    uint32_t qp_floor;
    uint32_t qp_ceiling;
    uint32_t keyframe_hint;
    uint32_t lookahead_depth;
    uint32_t arboris_regime;
    uint32_t vbv_buffer_kbps;
    uint32_t frame_index;
} obs_omega_arboris_plan_t;

typedef struct obs_omega_vram_report {
    uint32_t verdict;
    uint32_t total_vram_mb;
    uint32_t used_mb;
    uint32_t safety_margin_mb;
    uint32_t headroom_mb;
    uint32_t max_safe_overlay_mb;
    uint32_t min_enc_reserve_mb;
    uint32_t utilization_permille;
} obs_omega_vram_report_t;

typedef struct obs_omega_psnr_metrics {
    uint32_t mse_x100;
    uint32_t psnr_centidb;
    uint32_t max_abs_err;
    uint32_t sad_total_low32;
    uint32_t n_pixels;
    uint32_t quality_tier;
    uint32_t zero_err_pixels;
    uint32_t err_gt4_pixels;
} obs_omega_psnr_metrics_t;

/* Fail-closed identity verification. Must succeed (OBS_OMEGA_OK) before calls. */
uint32_t obs_omega_init(void);
const char *obs_omega_ident(void);

/* 1. BT.709 Studio-Swing RGBA8 -> NV12 (contiguous Y + interleaved UV). */
uint32_t obs_omega_rgba_to_nv12(
    const uint8_t *rgba, size_t rgba_len,
    uint8_t *nv12, size_t nv12_len,
    uint64_t width, uint64_t height,
    uint64_t *bytes_written);

/* 2. BT.2020 10-bit HDR RGBA8 -> P010 (MSB-aligned uint16 Y + interleaved UV). */
uint32_t obs_omega_rgba_to_p010(
    const uint8_t *rgba, size_t rgba_len,
    uint16_t *p010, size_t p010_elems,
    uint64_t width, uint64_t height,
    uint64_t *elems_written);

/* 3. Exact 2x box downscaler (4K->1080p, 1440p->720p) over RGBA8. */
uint32_t obs_omega_box_downscale_2x(
    const uint8_t *src, size_t src_len,
    uint8_t *dst, size_t dst_len,
    uint64_t src_w, uint64_t src_h,
    uint64_t *bytes_written);

/* 4. Zero-allocation Luma SAD scene-cut detector (is_cut in bit 32, sad_pm in low 32). */
uint32_t obs_omega_luma_sad_scene_cut(
    const uint8_t *prev_y, size_t prev_len,
    const uint8_t *curr_y, size_t curr_len,
    uint64_t n_pixels, uint64_t thresh_permille,
    uint64_t *packed_out);

/* 5. Perceptual 16x16 block spatial-variance Adaptive Quantization (int8 QP deltas). */
uint32_t obs_omega_aq_spatial_variance(
    const uint8_t *y_plane, size_t y_len,
    int8_t *out_qp_delta, size_t blocks_len,
    uint64_t width, uint64_t height,
    uint64_t *mean_complexity_pm);

/* 6. Online Arboris scene-complexity & motion bitrate lookahead + VBV guard. */
uint32_t obs_omega_arboris_bitrate(
    uint32_t *state, size_t state_len,
    obs_omega_arboris_plan_t *out_plan,
    uint64_t complexity_pm, uint64_t motion_pm, uint64_t target_kbps,
    uint64_t *recommended_kbps);

/* 7. Hard zero-OOM VRAM & encoder-reserve admission controller. */
uint32_t obs_omega_vram_admit(
    uint64_t total_vram_mb, uint64_t game_mb,
    uint64_t enc_reserve_mb, uint64_t overlay_mb,
    uint64_t mode_flags,
    obs_omega_vram_report_t *out_report,
    uint64_t *verdict_out);

/* 8. Deterministic integer MSE / PSNR-proxy quality receipt. */
uint32_t obs_omega_psnr_mse_receipt(
    const uint8_t *ref_y, size_t ref_len,
    const uint8_t *enc_y, size_t enc_len,
    uint64_t n_pixels,
    obs_omega_psnr_metrics_t *out_metrics,
    uint64_t *psnr_centidb);

#ifdef __cplusplus
}
#endif

#endif /* OBS_OMEGA_PLUGIN_H */
