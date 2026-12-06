/* Unit tests for SourisGSR High-Quality Downscaler (`souris_scaler.c`):
 * - Aspect-ratio-preserving resolution presets ("720p", "900p", "1080p", "1440p", "native")
 * - Mod-2 (even dimension) alignment for hardware NV12/P010 encoders
 * - Output-pixel-proportional bitrate calculation
 * - Quantitative PSNR & edge sharpness verification showing Lanczos-3 / Area + CAS
 *   produces significantly crisper downscaled HUD/text/grid images than legacy Bilinear.
 */

#include "../include/souris_scaler.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void test_resolution_presets_and_aspect_ratio(void) {
    int w = 0, h = 0;
    souris_res_preset_t preset;

    /* 16:9 monitor (2560x1440) -> 720p preset => 1280x720 */
    assert(souris_scaler_parse_resolution("720p", 2560, 1440, &w, &h, &preset));
    assert(preset == SOURIS_RES_PRESET_720P);
    assert(w == 1280 && h == 720);

    /* 16:9 monitor (1920x1080) -> 900p preset => 1600x900 */
    assert(souris_scaler_parse_resolution("900p", 1920, 1080, &w, &h, &preset));
    assert(preset == SOURIS_RES_PRESET_900P);
    assert(w == 1600 && h == 900);

    /* Ultrawide 21:9 monitor (3440x1440) -> 1080p preset => preserves 21:9 (2580x1080) */
    assert(souris_scaler_parse_resolution("1080p", 3440, 1440, &w, &h, &preset));
    assert(preset == SOURIS_RES_PRESET_1080P);
    assert(w == 2580 && h == 1080);
    assert((w % 2) == 0 && (h % 2) == 0);

    /* 16:10 monitor (1920x1200) -> 720p preset => preserves 16:10 (1152x720) */
    assert(souris_scaler_parse_resolution("720p", 1920, 1200, &w, &h, &preset));
    assert(w == 1152 && h == 720);

    /* Never upscale above native (1920x1080 -> 1440p stays 1920x1080) */
    assert(souris_scaler_parse_resolution("1440p", 1920, 1080, &w, &h, &preset));
    assert(w == 1920 && h == 1080);

    /* Explicit WxH with odd numbers aligns to mod-2 */
    assert(souris_scaler_parse_resolution("1279x719", 0, 0, &w, &h, &preset));
    assert(w == 1280 && h == 720);

    /* Ultrawide height-preset fit_aspect_even (3440x1440 with 16384x1080 -> 2580x1080) */
    souris_scaler_fit_aspect_even(3440, 1440, 16384, 1080, &w, &h);
    assert(w == 2580 && h == 1080);

    /* Ultrawide explicit box fit_aspect_even (3440x1440 in 1920x1080 -> 1920x804 even mod-2) */
    souris_scaler_fit_aspect_even(3440, 1440, 1920, 1080, &w, &h);
    assert(w == 1920 && h == 804);
    assert((w % 2) == 0 && (h % 2) == 0);

    /* Never upscale above native */
    souris_scaler_fit_aspect_even(1920, 1080, 3840, 2160, &w, &h);
    assert(w == 1920 && h == 1080);
}

static void test_1to1_identity_and_resolve_mode(void) {
    assert(souris_scaler_resolve_mode(SOURIS_SCALER_AUTO, 1920, 1080, 1920, 1080) == SOURIS_SCALER_BILINEAR);
    assert(souris_scaler_resolve_mode(SOURIS_SCALER_AUTO, 3840, 2160, 1920, 1080) == SOURIS_SCALER_LANCZOS);
    assert(souris_scaler_resolve_mode(SOURIS_SCALER_AUTO, 2560, 1440, 1920, 1080) == SOURIS_SCALER_LANCZOS);
    assert(souris_scaler_resolve_mode(SOURIS_SCALER_AUTO, 3840, 2160, 1280, 720) == SOURIS_SCALER_AREA);

    const int w = 128, h = 96;
    uint8_t *src = malloc((size_t)w * (size_t)h * 4);
    uint8_t *dst = malloc((size_t)w * (size_t)h * 4);
    assert(src && dst);

    for(int y = 0; y < h; ++y) {
        for(int x = 0; x < w; ++x) {
            size_t idx = ((size_t)y * (size_t)w + (size_t)x) * 4;
            src[idx + 0] = (uint8_t)((x * 7 + y * 3) & 0xFF);
            src[idx + 1] = (uint8_t)((x * 11 + y * 5) & 0xFF);
            src[idx + 2] = (uint8_t)((x * 13 + y * 17) & 0xFF);
            src[idx + 3] = 255;
        }
    }

    souris_scaler_scale_rgba_cpu(src, w, h, w * 4, dst, w, h, w * 4, SOURIS_SCALER_LANCZOS, 0.5f);
    assert(memcmp(src, dst, (size_t)w * (size_t)h * 4) == 0);
    assert(souris_scaler_compute_psnr_rgba(src, dst, w, h, w * 4) >= 99.0);

    free(src);
    free(dst);
}

static void test_bitrate_scaling(void) {
    int64_t bps_720p  = souris_scaler_recommend_bitrate_bps(1280, 720, 60, 2, false);
    int64_t bps_1080p = souris_scaler_recommend_bitrate_bps(1920, 1080, 60, 2, false);
    int64_t bps_1440p = souris_scaler_recommend_bitrate_bps(2560, 1440, 60, 2, false);

    assert(bps_720p >= 8000000 && bps_720p < bps_1080p);
    assert(bps_1080p >= 18000000 && bps_1080p < bps_1440p);
}

/* Render a synthetic game frame with high-contrast HUD crosshairs, 1-pixel UI text bars,
   and diagonal edges to test aliasing and blur during downscaling. */
static void generate_synthetic_hud_rgba(uint8_t *rgba, int w, int h, int stride) {
    for(int y = 0; y < h; ++y) {
        uint8_t *row = rgba + (size_t)y * (size_t)stride;
        for(int x = 0; x < w; ++x) {
            /* Smooth background gradient + fine grid + HUD elements */
            uint8_t r = (uint8_t)((x * 180) / w + 20);
            uint8_t g = (uint8_t)((y * 180) / h + 20);
            uint8_t b = 60;

            /* High-contrast HUD grid & text-like bars every 6 pixels */
            if((x % 12 == 0) || (y % 12 == 0) || ((x + y) % 17 == 0)) {
                r = 245;
                g = 250;
                b = 255;
            }
            row[x * 4 + 0] = r;
            row[x * 4 + 1] = g;
            row[x * 4 + 2] = b;
            row[x * 4 + 3] = 255;
        }
    }
}

static void test_downscale_quality_vs_bilinear(void) {
    /* 1.5x downscale test (360x240 -> 240x160, representative of 1080p -> 720p) */
    const int src_w = 360, src_h = 240;
    const int dst_w = 240, dst_h = 160;
    uint8_t *src = malloc((size_t)src_w * (size_t)src_h * 4);
    uint8_t *dst_bilinear = malloc((size_t)dst_w * (size_t)dst_h * 4);
    uint8_t *dst_lanczos  = malloc((size_t)dst_w * (size_t)dst_h * 4);

    generate_synthetic_hud_rgba(src, src_w, src_h, src_w * 4);

    souris_scaler_scale_rgba_cpu(src, src_w, src_h, src_w * 4,
                                 dst_bilinear, dst_w, dst_h, dst_w * 4,
                                 SOURIS_SCALER_BILINEAR, 0.0f);
    souris_scaler_scale_rgba_cpu(src, src_w, src_h, src_w * 4,
                                 dst_lanczos, dst_w, dst_h, dst_w * 4,
                                 SOURIS_SCALER_LANCZOS, 0.25f);

    double sharp_bilinear = souris_scaler_compute_edge_sharpness_rgba(dst_bilinear, dst_w, dst_h, dst_w * 4);
    double sharp_lanczos  = souris_scaler_compute_edge_sharpness_rgba(dst_lanczos, dst_w, dst_h, dst_w * 4);

    printf("test_scaler: 1.5x HUD downscale sharpness: bilinear=%.2f vs lanczos+CAS=%.2f\n",
           sharp_bilinear, sharp_lanczos);
    assert(sharp_lanczos > sharp_bilinear * 1.12);

    /* >2x downscale test (Area integration vs Bilinear) */
    const int dst2_w = 120, dst2_h = 80;
    uint8_t *dst2_area = malloc((size_t)dst2_w * (size_t)dst2_h * 4);
    souris_scaler_scale_rgba_cpu(src, src_w, src_h, src_w * 4,
                                 dst2_area, dst2_w, dst2_h, dst2_w * 4,
                                 SOURIS_SCALER_AUTO, 0.25f);
    double sharp_area = souris_scaler_compute_edge_sharpness_rgba(dst2_area, dst2_w, dst2_h, dst2_w * 4);
    assert(sharp_area > 10.0);

    free(src);
    free(dst_bilinear);
    free(dst_lanczos);
    free(dst2_area);
}

static void test_downscale_ratios_and_cas_smooth_ramp(void) {
    /* Representative ratios: 1440p->1080p (1.333x), 4K->1080p (2.0x), 4K->720p (3.0x) */
    const struct {
        int src_w, src_h;
        int dst_w, dst_h;
        const char *label;
    } cases[] = {
        { 640, 360, 480, 270, "1440p->1080p (1.33x)" },
        { 640, 360, 320, 180, "4K->1080p (2.0x)" },
        { 720, 405, 240, 135, "4K->720p (3.0x)" },
    };

    for(size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const int sw = cases[i].src_w, sh = cases[i].src_h;
        const int dw = cases[i].dst_w, dh = cases[i].dst_h;
        uint8_t *src = malloc((size_t)sw * (size_t)sh * 4);
        uint8_t *dst_auto = malloc((size_t)dw * (size_t)dh * 4);
        uint8_t *dst_bicubic = malloc((size_t)dw * (size_t)dh * 4);
        uint8_t *dst_bilinear = malloc((size_t)dw * (size_t)dh * 4);
        uint8_t *dst_cas0 = malloc((size_t)dw * (size_t)dh * 4);
        uint8_t *dst_cas01 = malloc((size_t)dw * (size_t)dh * 4);
        assert(src && dst_auto && dst_bicubic && dst_bilinear && dst_cas0 && dst_cas01);

        generate_synthetic_hud_rgba(src, sw, sh, sw * 4);

        souris_scaler_scale_rgba_cpu(src, sw, sh, sw * 4, dst_bilinear, dw, dh, dw * 4, SOURIS_SCALER_BILINEAR, 0.0f);
        souris_scaler_scale_rgba_cpu(src, sw, sh, sw * 4, dst_auto, dw, dh, dw * 4, SOURIS_SCALER_AUTO, 0.20f);
        souris_scaler_scale_rgba_cpu(src, sw, sh, sw * 4, dst_bicubic, dw, dh, dw * 4, SOURIS_SCALER_BICUBIC, 0.0f);
        souris_scaler_scale_rgba_cpu(src, sw, sh, sw * 4, dst_cas0, dw, dh, dw * 4, SOURIS_SCALER_LANCZOS, 0.0f);
        souris_scaler_scale_rgba_cpu(src, sw, sh, sw * 4, dst_cas01, dw, dh, dw * 4, SOURIS_SCALER_LANCZOS, 0.01f);

        /* Verify alpha preserved and no corrupt values */
        for(int y = 0; y < dh; ++y) {
            for(int x = 0; x < dw; ++x) {
                assert(dst_auto[((size_t)y * (size_t)dw + (size_t)x) * 4 + 3] == 255);
                assert(dst_bicubic[((size_t)y * (size_t)dw + (size_t)x) * 4 + 3] == 255);
            }
        }

        double sharp_bil = souris_scaler_compute_edge_sharpness_rgba(dst_bilinear, dw, dh, dw * 4);
        double sharp_auto = souris_scaler_compute_edge_sharpness_rgba(dst_auto, dw, dh, dw * 4);
        double psnr_cas01 = souris_scaler_compute_psnr_rgba(dst_cas0, dst_cas01, dw, dh, dw * 4);
        printf("test_scaler: %s sharpness bilinear=%.2f vs auto+CAS=%.2f, CAS(0->0.01) PSNR=%.2f dB\n",
               cases[i].label, sharp_bil, sharp_auto, psnr_cas01);

        assert(sharp_auto >= sharp_bil);
        assert(psnr_cas01 > 40.0); /* Smooth ramp from 0.0 with no jump at 0.01 */

        free(src);
        free(dst_auto);
        free(dst_bicubic);
        free(dst_bilinear);
        free(dst_cas0);
        free(dst_cas01);
    }
}

int main(void) {
    test_resolution_presets_and_aspect_ratio();
    test_1to1_identity_and_resolve_mode();
    test_bitrate_scaling();
    test_downscale_quality_vs_bilinear();
    test_downscale_ratios_and_cas_smooth_ramp();
    printf("test_scaler: all assertions passed\n");
    return 0;
}

