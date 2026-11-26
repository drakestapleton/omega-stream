/* SPDX-License-Identifier: Apache-2.0
 * adapter/obs/obs_omega_plugin.c
 *
 * Thin drop-in ABI v2 shared-library adapter (`libobs_omega.so`).
 * Zero business logic in C: verifies `omega2_ident_stream_unit()` fail-closed
 * and forwards every call directly to the embedded OM-2 machine code.
 */
#include "obs_omega_plugin.h"
#include "omega_stream_native.h"

#include <string.h>

static int g_ident_verified = 0;

static uint32_t ensure_ident(void)
{
    if (g_ident_verified)
        return OBS_OMEGA_OK;
    const char *id = omega2_ident_stream_unit();
    if (!id)
        return OBS_OMEGA_IDENT_FAIL;
    if (strcmp(id, OMEGA2_IDENT_stream_unit) != 0)
        return OBS_OMEGA_IDENT_FAIL;
    if (strstr(id, "abi=2 profile=OM-2") == NULL)
        return OBS_OMEGA_IDENT_FAIL;
    g_ident_verified = 1;
    return OBS_OMEGA_OK;
}

__attribute__((visibility("default")))
uint32_t obs_omega_init(void)
{
    return ensure_ident();
}

__attribute__((visibility("default")))
const char *obs_omega_ident(void)
{
    if (ensure_ident() != OBS_OMEGA_OK)
        return NULL;
    return omega2_ident_stream_unit();
}

__attribute__((visibility("default")))
uint32_t obs_omega_rgba_to_nv12(
    const uint8_t *rgba, size_t rgba_len,
    uint8_t *nv12, size_t nv12_len,
    uint64_t width, uint64_t height,
    uint64_t *bytes_written)
{
    uint32_t st = ensure_ident();
    if (st != OBS_OMEGA_OK)
        return st;
    uint64_t tmp = 0;
    uint64_t *dst = bytes_written ? bytes_written : &tmp;
    return omega2_stream_rgba_to_nv12_bt709(
        dst, rgba, (uint64_t)rgba_len, nv12, (uint64_t)nv12_len, width, height);
}

__attribute__((visibility("default")))
uint32_t obs_omega_rgba_to_p010(
    const uint8_t *rgba, size_t rgba_len,
    uint16_t *p010, size_t p010_elems,
    uint64_t width, uint64_t height,
    uint64_t *elems_written)
{
    uint32_t st = ensure_ident();
    if (st != OBS_OMEGA_OK)
        return st;
    uint64_t tmp = 0;
    uint64_t *dst = elems_written ? elems_written : &tmp;
    return omega2_stream_rgba_to_p010_bt2020(
        dst, rgba, (uint64_t)rgba_len, p010, (uint64_t)p010_elems, width, height);
}

__attribute__((visibility("default")))
uint32_t obs_omega_box_downscale_2x(
    const uint8_t *src, size_t src_len,
    uint8_t *dst, size_t dst_len,
    uint64_t src_w, uint64_t src_h,
    uint64_t *bytes_written)
{
    uint32_t st = ensure_ident();
    if (st != OBS_OMEGA_OK)
        return st;
    uint64_t tmp = 0;
    uint64_t *res = bytes_written ? bytes_written : &tmp;
    return omega2_stream_box_downscale_2x(
        res, src, (uint64_t)src_len, dst, (uint64_t)dst_len, src_w, src_h);
}

__attribute__((visibility("default")))
uint32_t obs_omega_luma_sad_scene_cut(
    const uint8_t *prev_y, size_t prev_len,
    const uint8_t *curr_y, size_t curr_len,
    uint64_t n_pixels, uint64_t thresh_permille,
    uint64_t *packed_out)
{
    uint32_t st = ensure_ident();
    if (st != OBS_OMEGA_OK)
        return st;
    uint64_t tmp = 0;
    uint64_t *res = packed_out ? packed_out : &tmp;
    return omega2_stream_luma_sad_scene_cut(
        res, prev_y, (uint64_t)prev_len, curr_y, (uint64_t)curr_len, n_pixels, thresh_permille);
}

__attribute__((visibility("default")))
uint32_t obs_omega_aq_spatial_variance(
    const uint8_t *y_plane, size_t y_len,
    int8_t *out_qp_delta, size_t blocks_len,
    uint64_t width, uint64_t height,
    uint64_t *mean_complexity_pm)
{
    uint32_t st = ensure_ident();
    if (st != OBS_OMEGA_OK)
        return st;
    uint64_t tmp = 0;
    uint64_t *res = mean_complexity_pm ? mean_complexity_pm : &tmp;
    return omega2_stream_aq_spatial_variance(
        res, y_plane, (uint64_t)y_len, out_qp_delta, (uint64_t)blocks_len, width, height);
}

__attribute__((visibility("default")))
uint32_t obs_omega_arboris_bitrate(
    uint32_t *state, size_t state_len,
    obs_omega_arboris_plan_t *out_plan,
    uint64_t complexity_pm, uint64_t motion_pm, uint64_t target_kbps,
    uint64_t *recommended_kbps)
{
    uint32_t st = ensure_ident();
    if (st != OBS_OMEGA_OK)
        return st;
    if (!out_plan)
        return OBS_OMEGA_BAD_ARG;
    uint32_t raw[8] = {0};
    uint64_t tmp = 0;
    uint64_t *res = recommended_kbps ? recommended_kbps : &tmp;
    st = omega2_stream_arboris_bitrate(
        res, state, (uint64_t)state_len, raw, complexity_pm, motion_pm, target_kbps);
    if (st == OBS_OMEGA_OK) {
        out_plan->recommended_kbps = raw[0];
        out_plan->qp_floor         = raw[1];
        out_plan->qp_ceiling       = raw[2];
        out_plan->keyframe_hint    = raw[3];
        out_plan->lookahead_depth  = raw[4];
        out_plan->arboris_regime   = raw[5];
        out_plan->vbv_buffer_kbps  = raw[6];
        out_plan->frame_index      = raw[7];
    }
    return st;
}

__attribute__((visibility("default")))
uint32_t obs_omega_vram_admit(
    uint64_t total_vram_mb, uint64_t game_mb,
    uint64_t enc_reserve_mb, uint64_t overlay_mb,
    uint64_t mode_flags,
    obs_omega_vram_report_t *out_report,
    uint64_t *verdict_out)
{
    uint32_t st = ensure_ident();
    if (st != OBS_OMEGA_OK)
        return st;
    if (!out_report)
        return OBS_OMEGA_BAD_ARG;
    uint32_t raw[8] = {0};
    uint64_t tmp = 0;
    uint64_t *res = verdict_out ? verdict_out : &tmp;
    st = omega2_stream_vram_admit(
        res, total_vram_mb, game_mb, enc_reserve_mb, overlay_mb, mode_flags, raw);
    if (st == OBS_OMEGA_OK) {
        out_report->verdict              = raw[0];
        out_report->total_vram_mb        = raw[1];
        out_report->used_mb              = raw[2];
        out_report->safety_margin_mb     = raw[3];
        out_report->headroom_mb          = raw[4];
        out_report->max_safe_overlay_mb  = raw[5];
        out_report->min_enc_reserve_mb   = raw[6];
        out_report->utilization_permille = raw[7];
    }
    return st;
}

__attribute__((visibility("default")))
uint32_t obs_omega_psnr_mse_receipt(
    const uint8_t *ref_y, size_t ref_len,
    const uint8_t *enc_y, size_t enc_len,
    uint64_t n_pixels,
    obs_omega_psnr_metrics_t *out_metrics,
    uint64_t *psnr_centidb)
{
    uint32_t st = ensure_ident();
    if (st != OBS_OMEGA_OK)
        return st;
    if (!out_metrics)
        return OBS_OMEGA_BAD_ARG;
    uint32_t raw[8] = {0};
    uint64_t tmp = 0;
    uint64_t *res = psnr_centidb ? psnr_centidb : &tmp;
    st = omega2_stream_psnr_mse_receipt(
        res, ref_y, (uint64_t)ref_len, enc_y, (uint64_t)enc_len, n_pixels, raw);
    if (st == OBS_OMEGA_OK) {
        out_metrics->mse_x100        = raw[0];
        out_metrics->psnr_centidb    = raw[1];
        out_metrics->max_abs_err     = raw[2];
        out_metrics->sad_total_low32 = raw[3];
        out_metrics->n_pixels        = raw[4];
        out_metrics->quality_tier    = raw[5];
        out_metrics->zero_err_pixels = raw[6];
        out_metrics->err_gt4_pixels  = raw[7];
    }
    return st;
}
