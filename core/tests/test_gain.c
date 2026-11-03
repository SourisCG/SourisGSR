/* Unit tests for SourisGSR audio DSP & metering (0..200% gain, soft-clip limiter
   at -1 dBFS, voice-band microphone noise suppression, and OBS stereo VU meter). */

#include "../include/souris_gain.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int approx_eq(float a, float b, float eps) {
    return fabsf(a - b) <= eps;
}

static void test_percent_gain_roundtrip(void) {
    assert(approx_eq(souris_volume_percent_to_gain(0), 0.0f, 1e-6f));
    assert(approx_eq(souris_volume_percent_to_gain(50), 0.5f, 1e-6f));
    assert(approx_eq(souris_volume_percent_to_gain(100), 1.0f, 1e-6f));
    assert(approx_eq(souris_volume_percent_to_gain(150), 1.5f, 1e-6f));
    assert(approx_eq(souris_volume_percent_to_gain(200), 2.0f, 1e-6f));
    assert(approx_eq(souris_volume_percent_to_gain(-25), 0.0f, 1e-6f));
    assert(approx_eq(souris_volume_percent_to_gain(250), 2.0f, 1e-6f));

    for(int p = 0; p <= 200; ++p) {
        float g = souris_volume_percent_to_gain(p);
        assert(souris_volume_gain_to_percent(g) == p);
    }

    assert(approx_eq(souris_volume_percent_to_db(0), -60.0f, 1e-3f));
    assert(approx_eq(souris_volume_percent_to_db(100), 0.0f, 1e-3f));
    assert(approx_eq(souris_volume_percent_to_db(200), 6.0206f, 1e-2f));
    assert(souris_volume_db_to_percent(0.0f) == 100);
    assert(souris_volume_db_to_percent(6.0206f) == 200);
}

static void test_float_and_int_scaling(void) {
    float buf[4] = { -1.0f, -0.5f, 0.25f, 1.0f };
    souris_gain_apply_flt(buf, 4, 0.5f);
    assert(approx_eq(buf[0], -0.5f, 1e-6f));
    assert(approx_eq(buf[1], -0.25f, 1e-6f));
    assert(approx_eq(buf[2], 0.125f, 1e-6f));
    assert(approx_eq(buf[3], 0.5f, 1e-6f));

    souris_gain_apply_flt(buf, 4, 0.0f);
    for(int i = 0; i < 4; ++i)
        assert(buf[i] == 0.0f);

    int16_t s16[4] = { -32768, -10000, 10000, 32767 };
    souris_gain_apply_s16(s16, 4, 0.5f);
    assert(s16[0] == -16384);
    assert(s16[1] == -5000);
    assert(s16[2] == 5000);
    assert(s16[3] == 16384);
}

static void test_soft_clip_limiter_200_percent(void) {
    souris_limiter_t lim;
    souris_limiter_init(&lim, 48000);

    float ch0[512], ch1[512];
    for(int i = 0; i < 512; ++i) {
        float s = 0.85f * sinf(2.0f * (float)M_PI * 440.0f * (float)i / 48000.0f);
        ch0[i] = s;
        ch1[i] = -s;
    }
    uint8_t *planes[2] = { (uint8_t*)ch0, (uint8_t*)ch1 };

    /* Boost by 200% (gain = 2.0f -> raw peak would be 1.70f, hard clipping!)
       With the soft-clip limiter active, no sample may exceed -1.0 dBFS (~0.89125f). */
    souris_gain_and_limit_apply_planes(planes, 2, 512, AV_SAMPLE_FMT_FLTP, 2.0f, &lim);

    float max_seen = 0.0f;
    for(int i = 0; i < 512; ++i) {
        float a0 = fabsf(ch0[i]);
        float a1 = fabsf(ch1[i]);
        assert(a0 <= SOURIS_LIMITER_DEFAULT_CEILING_LINEAR + 1e-4f);
        assert(a1 <= SOURIS_LIMITER_DEFAULT_CEILING_LINEAR + 1e-4f);
        if(a0 > max_seen) max_seen = a0;
    }
    assert(max_seen > 0.75f);
}

static void test_mic_noise_suppression(void) {
    souris_denoise_t dn;
    souris_denoise_init(&dn, 48000);
    dn.enabled = true;

    /* Feed low-level rumble (40 Hz) + quiet hiss (amplitude 0.003) for 4096 samples (~85 ms) */
    float noise_buf[4096];
    double rms_in = 0.0, rms_out = 0.0;
    for(int i = 0; i < 4096; ++i) {
        float rumble = 0.008f * sinf(2.0f * (float)M_PI * 40.0f * (float)i / 48000.0f);
        float hiss   = 0.003f * ((i & 1) ? 1.0f : -1.0f);
        noise_buf[i] = rumble + hiss;
        if(i >= 2048)
            rms_in += (double)noise_buf[i] * (double)noise_buf[i];
    }
    uint8_t *planes[1] = { (uint8_t*)noise_buf };
    souris_denoise_process_planes(&dn, planes, 1, 4096, AV_SAMPLE_FMT_FLT);
    for(int i = 2048; i < 4096; ++i)
        rms_out += (double)noise_buf[i] * (double)noise_buf[i];

    rms_in = sqrt(rms_in / 2048.0);
    rms_out = sqrt(rms_out / 2048.0);
    /* Noise floor should be significantly attenuated */
    assert(rms_out < rms_in * 0.45);

    /* Now feed a clear 400 Hz voice tone at amplitude 0.40f — it should pass through cleanly */
    float voice_buf[1024];
    for(int i = 0; i < 1024; ++i)
        voice_buf[i] = 0.40f * sinf(2.0f * (float)M_PI * 400.0f * (float)i / 48000.0f);
    uint8_t *vplanes[1] = { (uint8_t*)voice_buf };
    souris_denoise_process_planes(&dn, vplanes, 1, 1024, AV_SAMPLE_FMT_FLT);
    float tail_peak = 0.0f;
    for(int i = 512; i < 1024; ++i) {
        if(fabsf(voice_buf[i]) > tail_peak)
            tail_peak = fabsf(voice_buf[i]);
    }
    assert(tail_peak > 0.35f);
}

static void test_stereo_vu_meter_and_peak_hold(void) {
    souris_vu_meter_t meter;
    souris_vu_meter_init(&meter);

    float l[256], r[256];
    for(int i = 0; i < 256; ++i) {
        l[i] = 0.5f;  /* ~ -6.02 dBFS (Red zone) */
        r[i] = 0.1f;  /* -20.0 dBFS (Yellow/Green boundary) */
    }
    uint8_t *planes[2] = { (uint8_t*)l, (uint8_t*)r };
    souris_vu_reading_t vu;
    souris_vu_meter_update_planes(&meter, planes, 2, 256, AV_SAMPLE_FMT_FLTP, 100, &vu);

    assert(approx_eq(vu.peak_l, 0.5f, 1e-4f));
    assert(approx_eq(vu.peak_r, 0.1f, 1e-4f));
    assert(approx_eq(vu.dbfs_peak_l, -6.0206f, 0.05f));
    assert(approx_eq(vu.dbfs_peak_r, -20.0f, 0.05f));
    assert(approx_eq(vu.peak_hold_l, 0.5f, 1e-4f));
    assert(!vu.clipping);

    /* Feed silence at t = 1000ms (within 1500ms hold window): peak_hold_l must remain 0.5f */
    memset(l, 0, sizeof(l));
    memset(r, 0, sizeof(r));
    souris_vu_meter_update_planes(&meter, planes, 2, 256, AV_SAMPLE_FMT_FLTP, 1000, &vu);
    assert(approx_eq(vu.peak_hold_l, 0.5f, 1e-4f));

    /* Feed silence at t = 2000ms (past 1500ms hold window): peak_hold_l must decay */
    souris_vu_meter_update_planes(&meter, planes, 2, 256, AV_SAMPLE_FMT_FLTP, 2000, &vu);
    assert(vu.peak_hold_l < 0.5f);
}

int main(void) {
    test_percent_gain_roundtrip();
    test_float_and_int_scaling();
    test_soft_clip_limiter_200_percent();
    test_mic_noise_suppression();
    test_stereo_vu_meter_and_peak_hold();
    printf("test_gain: all assertions passed\n");
    return 0;
}
