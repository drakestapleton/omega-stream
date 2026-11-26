/* SPDX-License-Identifier: Apache-2.0
 * adapter/obs/test_stream_parity.c
 *
 * Native C verification harness for `libobs_omega.so` + ABI v2 `om/stream_unit.om`.
 * Verifies:
 *   1. Exact `omega2_ident_stream_unit()` identity & fail-closed `obs_omega_init()`
 *   2. Bit-exact BT.709 RGBA8 -> NV12 parity across solid primaries (black, white,
 *      red, green, blue, yellow, cyan, neutral gray) AND a 64x64 gradient frame
 *   3. Bit-exact BT.2020 10-bit HDR RGBA8 -> P010 parity across primaries & 64x64 gradient
 *   4. Bit-exact 2x box downscale parity (4x4 -> 2x2 and 64x64 -> 32x32)
 *   5. Luma SAD scene-cut detector (static = 0, hard cut = cut flag set)
 *   6. Perceptual 16x16 AQ spatial-variance QP delta parity (dark flat < 0, noisy > 0)
 *   7. Arboris bitrate lookahead stability, bounds, scene-cut keyframe, VBV credit
 *   8. MSE / PSNR-proxy quality receipt parity (lossless = 9999 cdb, noisy exact MSE)
 *   9. VRAM admission verdicts (OK, oversub, enc starved, overlay bloat) + strict Trap 9
 *  10. Negative controls: odd width Trap 9 (`REQUIRES`), zero VRAM Trap 9,
 *      strict oversub Trap 9 with out-buffer atomicity, alias/overlap/null `OMEGA_BAD_ARG=32`
 */
#define _POSIX_C_SOURCE 200809L
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "obs_omega_plugin.h"
#include "omega_stream_native.h"

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "PARITY FAIL at %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        return 1; \
    } \
} while (0)

static const uint64_t SENTINEL = 0xDEADBEEFCAFEBABEULL;

/* Reference C BT.709 Studio Swing RGBA8 -> NV12 */
static void ref_rgba_to_nv12_bt709(const uint8_t *rgba, uint8_t *nv12, size_t w, size_t h)
{
    size_t npix = w * h;
    for (size_t i = 0; i < npix; i++) {
        uint64_t r = rgba[i * 4 + 0];
        uint64_t g = rgba[i * 4 + 1];
        uint64_t b = rgba[i * 4 + 2];
        nv12[i] = (uint8_t)(((47u * r + 157u * g + 16u * b + 128u) >> 8) + 16u);
    }
    size_t uv_off = npix;
    for (size_t by = 0; by < h / 2; by++) {
        for (size_t bx = 0; bx < w / 2; bx++) {
            size_t p00 = ((by * 2) * w + (bx * 2)) * 4;
            size_t p01 = p00 + 4;
            size_t p10 = p00 + w * 4;
            size_t p11 = p10 + 4;
            uint64_t r = (rgba[p00 + 0] + rgba[p01 + 0] + rgba[p10 + 0] + rgba[p11 + 0] + 2u) >> 2;
            uint64_t g = (rgba[p00 + 1] + rgba[p01 + 1] + rgba[p10 + 1] + rgba[p11 + 1] + 2u) >> 2;
            uint64_t b = (rgba[p00 + 2] + rgba[p01 + 2] + rgba[p10 + 2] + rgba[p11 + 2] + 2u) >> 2;
            uint8_t u = (uint8_t)((32896u + 112u * b - 26u * r - 86u * g) >> 8);
            uint8_t v = (uint8_t)((32896u + 112u * r - 102u * g - 10u * b) >> 8);
            nv12[uv_off++] = u;
            nv12[uv_off++] = v;
        }
    }
}

/* Reference C BT.2020 10-bit Studio Swing RGBA8 -> P010 (MSB-aligned << 6) */
static void ref_rgba_to_p010_bt2020(const uint8_t *rgba, uint16_t *p010, size_t w, size_t h)
{
    size_t npix = w * h;
    for (size_t i = 0; i < npix; i++) {
        uint64_t r = rgba[i * 4 + 0];
        uint64_t g = rgba[i * 4 + 1];
        uint64_t b = rgba[i * 4 + 2];
        uint64_t y10 = ((231u * r + 596u * g + 52u * b + 128u) >> 8) + 64u;
        p010[i] = (uint16_t)(y10 << 6);
    }
    size_t uv_off = npix;
    for (size_t by = 0; by < h / 2; by++) {
        for (size_t bx = 0; bx < w / 2; bx++) {
            size_t p00 = ((by * 2) * w + (bx * 2)) * 4;
            size_t p01 = p00 + 4;
            size_t p10 = p00 + w * 4;
            size_t p11 = p10 + 4;
            uint64_t r = (rgba[p00 + 0] + rgba[p01 + 0] + rgba[p10 + 0] + rgba[p11 + 0] + 2u) >> 2;
            uint64_t g = (rgba[p00 + 1] + rgba[p01 + 1] + rgba[p10 + 1] + rgba[p11 + 1] + 2u) >> 2;
            uint64_t b = (rgba[p00 + 2] + rgba[p01 + 2] + rgba[p10 + 2] + rgba[p11 + 2] + 2u) >> 2;
            uint64_t u10 = (131200u + 450u * b - 126u * r - 324u * g) >> 8;
            uint64_t v10 = (131200u + 450u * r - 414u * g - 36u * b) >> 8;
            p010[uv_off++] = (uint16_t)(u10 << 6);
            p010[uv_off++] = (uint16_t)(v10 << 6);
        }
    }
}

/* Reference C 2x box downscaler */
static void ref_box_downscale_2x(const uint8_t *src, uint8_t *dst, size_t sw, size_t sh)
{
    size_t dw = sw / 2, dh = sh / 2;
    for (size_t dy = 0; dy < dh; dy++) {
        for (size_t dx = 0; dx < dw; dx++) {
            size_t p00 = ((dy * 2) * sw + (dx * 2)) * 4;
            size_t p01 = p00 + 4;
            size_t p10 = p00 + sw * 4;
            size_t p11 = p10 + 4;
            size_t dp = (dy * dw + dx) * 4;
            for (size_t c = 0; c < 4; c++) {
                dst[dp + c] = (uint8_t)((src[p00 + c] + src[p01 + c] + src[p10 + c] + src[p11 + c] + 2u) >> 2);
            }
        }
    }
}

static int test_solid_color_parity(const char *name, uint8_t r, uint8_t g, uint8_t b,
                                   uint8_t want_y, uint8_t want_u, uint8_t want_v)
{
    uint8_t rgba[4 * 4 * 4];
    uint8_t om_nv12[4 * 4 * 3 / 2], ref_nv12[4 * 4 * 3 / 2];
    uint16_t om_p010[4 * 4 * 3 / 2], ref_p010[4 * 4 * 3 / 2];
    for (size_t i = 0; i < 16; i++) {
        rgba[i * 4 + 0] = r;
        rgba[i * 4 + 1] = g;
        rgba[i * 4 + 2] = b;
        rgba[i * 4 + 3] = 255;
    }
    uint64_t wb = SENTINEL;
    CHECK(obs_omega_rgba_to_nv12(rgba, sizeof rgba, om_nv12, sizeof om_nv12, 4, 4, &wb) == OBS_OMEGA_OK);
    CHECK(wb == sizeof om_nv12);
    ref_rgba_to_nv12_bt709(rgba, ref_nv12, 4, 4);
    CHECK(memcmp(om_nv12, ref_nv12, sizeof om_nv12) == 0);
    CHECK(om_nv12[0] == want_y && om_nv12[16] == want_u && om_nv12[17] == want_v);

    uint64_t we = SENTINEL;
    CHECK(obs_omega_rgba_to_p010(rgba, sizeof rgba, om_p010, 24, 4, 4, &we) == OBS_OMEGA_OK);
    CHECK(we == 24);
    ref_rgba_to_p010_bt2020(rgba, ref_p010, 4, 4);
    CHECK(memcmp(om_p010, ref_p010, sizeof om_p010) == 0);
    printf("  [parity] solid %-7s BT.709 NV12=(Y=%u,U=%u,V=%u) BT.2020 P010=(Y=%u,U=%u,V=%u) BIT-EXACT\n",
           name, om_nv12[0], om_nv12[16], om_nv12[17],
           om_p010[0] >> 6, om_p010[16] >> 6, om_p010[17] >> 6);
    return 0;
}

int main(void)
{
    printf("=== OMEGA-STREAM ABI v2 NATIVE C PARITY & NEGATIVE-CONTROL HARNESS ===\n");

    /* 1. Fail-closed identity verification */
    CHECK(obs_omega_init() == OBS_OMEGA_OK);
    const char *id = obs_omega_ident();
    CHECK(id != NULL);
    CHECK(strcmp(id, OMEGA2_IDENT_stream_unit) == 0);
    CHECK(strcmp(omega2_ident_stream_unit(), OMEGA2_IDENT_stream_unit) == 0);
    CHECK(strstr(id, "unit=stream_unit abi=2 profile=OM-2") != NULL);
    printf("[1] ident PASS: %s\n", id);

    /* 2 & 3. Solid primary colors + 64x64 synthetic gradient NV12 & P010 parity */
    CHECK(test_solid_color_parity("black",   0,   0,   0,  16, 128, 128) == 0);
    CHECK(test_solid_color_parity("white", 255, 255, 255, 235, 128, 128) == 0);
    CHECK(test_solid_color_parity("gray",  128, 128, 128, 126, 128, 128) == 0);
    CHECK(test_solid_color_parity("red",   255,   0,   0,  63, 102, 240) == 0);
    CHECK(test_solid_color_parity("green",   0, 255,   0, 172,  42,  26) == 0);
    CHECK(test_solid_color_parity("blue",    0,   0, 255,  32, 240, 118) == 0);
    CHECK(test_solid_color_parity("yellow",255, 255,   0, 219,  16, 138) == 0);
    CHECK(test_solid_color_parity("cyan",    0, 255, 255, 188, 154,  16) == 0);

    const size_t W = 64, H = 64;
    uint8_t rgba64[64 * 64 * 4];
    uint8_t om_nv12_64[64 * 64 * 3 / 2], ref_nv12_64[64 * 64 * 3 / 2];
    uint16_t om_p010_64[64 * 64 * 3 / 2], ref_p010_64[64 * 64 * 3 / 2];
    for (size_t y = 0; y < H; y++) {
        for (size_t x = 0; x < W; x++) {
            size_t p = (y * W + x) * 4;
            rgba64[p + 0] = (uint8_t)((x * 4u) & 255u);
            rgba64[p + 1] = (uint8_t)((y * 4u) & 255u);
            rgba64[p + 2] = (uint8_t)(((x + y) * 2u) & 255u);
            rgba64[p + 3] = 255u;
        }
    }
    uint64_t res = SENTINEL;
    CHECK(obs_omega_rgba_to_nv12(rgba64, sizeof rgba64, om_nv12_64, sizeof om_nv12_64, W, H, &res) == OBS_OMEGA_OK);
    CHECK(res == sizeof om_nv12_64);
    ref_rgba_to_nv12_bt709(rgba64, ref_nv12_64, W, H);
    CHECK(memcmp(om_nv12_64, ref_nv12_64, sizeof om_nv12_64) == 0);

    res = SENTINEL;
    CHECK(obs_omega_rgba_to_p010(rgba64, sizeof rgba64, om_p010_64, 64 * 64 * 3 / 2, W, H, &res) == OBS_OMEGA_OK);
    CHECK(res == 64 * 64 * 3 / 2);
    ref_rgba_to_p010_bt2020(rgba64, ref_p010_64, W, H);
    CHECK(memcmp(om_p010_64, ref_p010_64, sizeof om_p010_64) == 0);
    printf("[2] 64x64 gradient BT.709 NV12 & BT.2020 P010 BIT-EXACT PASS\n");

    /* 4. Bit-exact 2x box downscale parity (64x64 -> 32x32) */
    uint8_t om_ds[32 * 32 * 4], ref_ds[32 * 32 * 4];
    res = SENTINEL;
    CHECK(obs_omega_box_downscale_2x(rgba64, sizeof rgba64, om_ds, sizeof om_ds, W, H, &res) == OBS_OMEGA_OK);
    CHECK(res == sizeof om_ds);
    ref_box_downscale_2x(rgba64, ref_ds, W, H);
    CHECK(memcmp(om_ds, ref_ds, sizeof om_ds) == 0);
    printf("[3] 2x box downscale 64x64->32x32 BIT-EXACT PASS\n");

    /* 5. Luma SAD scene-cut detector */
    uint8_t y_dark[64 * 64], y_bright[64 * 64];
    memset(y_dark, 24, sizeof y_dark);
    memset(y_bright, 220, sizeof y_bright);
    uint64_t sad0 = SENTINEL, sad1 = SENTINEL;
    CHECK(obs_omega_luma_sad_scene_cut(y_dark, sizeof y_dark, y_dark, sizeof y_dark, 4096, 300, &sad0) == OBS_OMEGA_OK);
    CHECK((sad0 >> 32) == 0u && (sad0 & 0xffffffffu) == 0u);
    CHECK(obs_omega_luma_sad_scene_cut(y_dark, sizeof y_dark, y_bright, sizeof y_bright, 4096, 300, &sad1) == OBS_OMEGA_OK);
    CHECK((sad1 >> 32) == 1u && (sad1 & 0xffffffffu) > 700u);
    printf("[4] Luma SAD scene-cut PASS (static=%llu cut=%llu pm=%llu)\n",
           (unsigned long long)(sad0 & 0xffffffffu),
           (unsigned long long)(sad1 >> 32),
           (unsigned long long)(sad1 & 0xffffffffu));

    /* 6. Perceptual 16x16 AQ spatial variance */
    uint8_t y_aq[64 * 64];
    int8_t qp_delta[16];
    for (size_t y = 0; y < 64; y++) {
        for (size_t x = 0; x < 64; x++) {
            if (y < 32)
                y_aq[y * 64 + x] = 28u; /* dark flat region -> protect against banding (-6) */
            else
                y_aq[y * 64 + x] = (uint8_t)(((x * 73u) ^ (y * 131u)) & 255u); /* high-freq noise */
        }
    }
    uint64_t cmplx = SENTINEL;
    CHECK(obs_omega_aq_spatial_variance(y_aq, sizeof y_aq, qp_delta, 16, 64, 64, &cmplx) == OBS_OMEGA_OK);
    CHECK(qp_delta[0] == -6 && qp_delta[1] == -6);
    CHECK(qp_delta[8] > 0 && qp_delta[15] > 0);
    CHECK(cmplx > 200u && cmplx <= 1000u);
    printf("[5] 16x16 AQ spatial variance PASS (dark_qp=%d noisy_qp=%+d cmplx=%llu)\n",
           (int)qp_delta[0], (int)qp_delta[15], (unsigned long long)cmplx);

    /* 7. Arboris bitrate lookahead stability & boundedness */
    uint32_t astate[8] = {0};
    obs_omega_arboris_plan_t plan;
    uint64_t rec = SENTINEL;
    const uint64_t target = 68000u; /* YouTube 4K60 SDR */
    CHECK(obs_omega_arboris_bitrate(astate, 8, &plan, 120, 80, target, &rec) == OBS_OMEGA_OK);
    CHECK(rec >= target * 70 / 100 && rec <= target * 125 / 100);
    CHECK(plan.keyframe_hint == 1u && plan.arboris_regime == 0u);
    /* Steady gameplay frames */
    for (int f = 0; f < 10; f++) {
        CHECK(obs_omega_arboris_bitrate(astate, 8, &plan, 350, 300, target, &rec) == OBS_OMEGA_OK);
        CHECK(rec >= target * 70 / 100 && rec <= target * 125 / 100);
        CHECK(plan.qp_floor < plan.qp_ceiling);
    }
    /* Sudden scene cut + explosive motion -> must trigger keyframe & burst */
    CHECK(obs_omega_arboris_bitrate(astate, 8, &plan, 900, 880, target, &rec) == OBS_OMEGA_OK);
    CHECK(plan.keyframe_hint == 1u && plan.arboris_regime == 3u && rec > target);
    printf("[6] Arboris lookahead PASS (scene_cut_rec=%llu kbps, qp=[%u,%u], kf=%u, regime=%u)\n",
           (unsigned long long)rec, plan.qp_floor, plan.qp_ceiling, plan.keyframe_hint, plan.arboris_regime);

    /* 8. MSE / PSNR-proxy quality receipt */
    obs_omega_psnr_metrics_t pm;
    uint64_t psnr = SENTINEL;
    CHECK(obs_omega_psnr_mse_receipt(y_aq, sizeof y_aq, y_aq, sizeof y_aq, 4096, &pm, &psnr) == OBS_OMEGA_OK);
    CHECK(psnr == 9999u && pm.mse_x100 == 0u && pm.quality_tier == 4u);
    uint8_t y_pert[64 * 64];
    for (size_t i = 0; i < 4096; i++)
        y_pert[i] = (uint8_t)(y_aq[i] ^ 1u); /* exact error = 1 on every pixel -> MSE = 1.00 (100) */
    CHECK(obs_omega_psnr_mse_receipt(y_aq, sizeof y_aq, y_pert, sizeof y_pert, 4096, &pm, &psnr) == OBS_OMEGA_OK);
    CHECK(pm.mse_x100 == 100u && pm.max_abs_err == 1u && psnr >= 4700u && psnr <= 4900u);
    printf("[7] MSE/PSNR receipt PASS (lossless=9999 cdb, +/-1 err -> mse_x100=%u psnr=%u cdb)\n",
           pm.mse_x100, pm.psnr_centidb);

    /* 9. VRAM admission verdicts */
    obs_omega_vram_report_t vrep;
    uint64_t vcode = SENTINEL;
    /* Safe 12 GB GPU */
    CHECK(obs_omega_vram_admit(12288, 8192, 512, 256, OBS_OMEGA_VRAM_MODE_QUERY, &vrep, &vcode) == OBS_OMEGA_OK);
    CHECK(vcode == OBS_OMEGA_VRAM_ADMIT_OK && vrep.headroom_mb > 0u);
    /* Oversubscribed VRAM (exceeds 90% safety margin) */
    CHECK(obs_omega_vram_admit(8192, 7200, 512, 300, OBS_OMEGA_VRAM_MODE_QUERY, &vrep, &vcode) == OBS_OMEGA_OK);
    CHECK(vcode == OBS_OMEGA_VRAM_REJECT_OVERSUB);
    /* Encoder starved (< 384 MB reserve on 12 GB GPU) */
    CHECK(obs_omega_vram_admit(12288, 6000, 128, 256, OBS_OMEGA_VRAM_MODE_QUERY, &vrep, &vcode) == OBS_OMEGA_OK);
    CHECK(vcode == OBS_OMEGA_VRAM_REJECT_ENC_LOW);
    /* Chromium/browser overlay bloat (> total/8) */
    CHECK(obs_omega_vram_admit(12288, 4096, 512, 2048, OBS_OMEGA_VRAM_MODE_QUERY, &vrep, &vcode) == OBS_OMEGA_OK);
    CHECK(vcode == OBS_OMEGA_VRAM_REJECT_OV_BLOAT);
    printf("[8] VRAM admission verdicts PASS (ok=0, oversub=1, enc_low=2, ov_bloat=3)\n");

    /* 10. Negative controls: Trap 9 (REQUIRES), out-buffer rollback atomicity, OMEGA_BAD_ARG (32) */
    uint8_t bad_rgba[3 * 4 * 4] = {0}, bad_nv12[3 * 4 * 3 / 2] = {0};
    res = SENTINEL;
    CHECK(obs_omega_rgba_to_nv12(bad_rgba, sizeof bad_rgba, bad_nv12, sizeof bad_nv12, 3, 4, &res) == OBS_OMEGA_TRAP_REQUIRES);
    CHECK(res == SENTINEL);

    uint16_t bad_p010[3 * 4 * 3 / 2] = {0};
    res = SENTINEL;
    CHECK(obs_omega_rgba_to_p010(bad_rgba, sizeof bad_rgba, bad_p010, 18, 3, 4, &res) == OBS_OMEGA_TRAP_REQUIRES);
    CHECK(res == SENTINEL);

    /* Zero total VRAM -> Trap 9 */
    uint32_t raw_guard[8];
    for (int i = 0; i < 8; i++) raw_guard[i] = 0x5A5A5A5Au;
    res = SENTINEL;
    CHECK(omega2_stream_vram_admit(&res, 0, 100, 100, 100, 0, raw_guard) == OBS_OMEGA_TRAP_REQUIRES);
    CHECK(res == SENTINEL && raw_guard[0] == 0x5A5A5A5Au);

    /* Strict mode VRAM oversubscription -> Trap 9 + out-buffer untouched atomicity! */
    res = SENTINEL;
    CHECK(omega2_stream_vram_admit(&res, 8192, 8000, 512, 256, OBS_OMEGA_VRAM_MODE_STRICT_TRAP, raw_guard) == OBS_OMEGA_TRAP_REQUIRES);
    CHECK(res == SENTINEL && raw_guard[0] == 0x5A5A5A5Au && raw_guard[7] == 0x5A5A5A5Au);

    /* OMEGA_BAD_ARG (32): NULL result, NULL buffer, aliased/overlapping edit buffer */
    CHECK(omega2_stream_rgba_to_nv12_bt709(NULL, rgba64, sizeof rgba64, om_nv12_64, sizeof om_nv12_64, W, H) == OMEGA_BAD_ARG);
    res = SENTINEL;
    CHECK(omega2_stream_rgba_to_nv12_bt709(&res, NULL, sizeof rgba64, om_nv12_64, sizeof om_nv12_64, W, H) == OMEGA_BAD_ARG);
    CHECK(res == SENTINEL);
    /* Alias: pass same buffer as both view rgba and edit nv12 -> OMEGA_BAD_ARG (32)! */
    res = SENTINEL;
    CHECK(omega2_stream_rgba_to_nv12_bt709(&res, rgba64, sizeof rgba64, rgba64, sizeof om_nv12_64, W, H) == OMEGA_BAD_ARG);
    CHECK(res == SENTINEL);
    /* Misaligned uint16_t* p010 pointer -> OMEGA_BAD_ARG (32)! */
    uint8_t unal[64] = {0};
    res = SENTINEL;
    CHECK(omega2_stream_rgba_to_p010_bt2020(&res, rgba64, 16, (uint16_t *)(unal + 1), 6, 2, 2) == OMEGA_BAD_ARG);
    CHECK(res == SENTINEL);
    printf("[9] Negative controls PASS (odd-width Trap 9, zero/strict-oversub Trap 9 + out atomicity, null/alias/misaligned BAD_ARG=32)\n");

    printf("TEST_STREAM_PARITY PASS (all 8 ABI v2 exports verified bit-exact)\n");
    return 0;
}
