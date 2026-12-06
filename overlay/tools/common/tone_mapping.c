#include "tone_mapping.h"

#include <math.h>

#define PQ_M1       (2610.0f / 16384.0f)
#define PQ_M2       (2523.0f / 4096.0f * 128.0f)
#define PQ_C1       (3424.0f / 4096.0f)
#define PQ_C2       (2413.0f / 4096.0f * 32.0f)
#define PQ_C3       (2392.0f / 4096.0f * 32.0f)
#define PQ_MAX_NITS 10000.0f

#define SDR_WHITE_NITS     203.0f
#define SDR_CONTRAST       1000.0f
#define TONEMAP_SATURATION 1.2f

#define KNEE_DEFAULT    0.4f
#define KNEE_ADAPTATION 0.4f
#define KNEE_MIN        0.1f
#define KNEE_MAX        0.8f
#define SLOPE_TUNING    1.5f
#define SLOPE_OFFSET    0.2f
#define SPLINE_CONTRAST 0.5f

#define HLG_A            0.17883277f
#define HLG_B            0.28466892f
#define HLG_C            0.55991073f
#define HLG_SYSTEM_GAMMA 1.2f

static const float BT2020_LUMA[3] = { 0.2627f, 0.6780f, 0.0593f };
static const float BT2020_TO_BT709[3][3] = {
    {  1.660491f, -0.587641f, -0.072850f },
    { -0.124550f,  1.132900f, -0.008349f },
    { -0.018151f, -0.100579f,  1.118730f },
};

static float clampf(float value, float min, float max) {
    return value < min ? min : value > max ? max : value;
}

static float lerpf(float a, float b, float t) {
    return a + (b - a) * t;
}

static float nits_to_pq(float nits) {
    const float y = powf(clampf(nits / PQ_MAX_NITS, 0.0f, 1.0f), PQ_M1);
    return powf((PQ_C1 + PQ_C2 * y) / (1.0f + PQ_C3 * y), PQ_M2);
}

static tone_curve identity_tone_curve(void) {
    return (tone_curve){ .knee = { 0.0f, 0.0f, 1.0f }, .shape = { 0.0f, 0.0f, 0.0f } };
}

static tone_curve spline_tone_curve(float src_max, float dst_min, float dst_max) {
    const float src_knee = KNEE_DEFAULT * src_max;
    const float adapted_knee = lerpf(dst_min, dst_max, KNEE_DEFAULT);
    const float dst_knee = clampf(lerpf(src_knee, adapted_knee, KNEE_ADAPTATION), lerpf(dst_min, dst_max, KNEE_MIN), lerpf(dst_min, dst_max, KNEE_MAX));
    const float slope_ratio = clampf(SLOPE_TUNING * (src_max / dst_max - 1.0f), SLOPE_OFFSET, 1.0f + SLOPE_OFFSET);
    const float slope = powf((dst_knee - dst_min) / src_knee, (1.0f - SPLINE_CONTRAST) * slope_ratio);

    const float in_min = -src_knee;
    const float in_max = src_max - src_knee;
    const float out_min = dst_min - dst_knee;
    const float out_max = dst_max - dst_knee;
    const float twice_in_max_squared = 2.0f * in_max * in_max;
    return (tone_curve){
        .knee = { src_knee, dst_knee, slope },
        .shape = {
            (out_min - slope * in_min) / (in_min * in_min),
            (slope * in_max - out_max) / (in_max * twice_in_max_squared),
            -3.0f * (slope * in_max - out_max) / twice_in_max_squared,
        },
    };
}

tone_mapping tone_mapping_to_sdr(float source_peak_nits) {
    const float max_pq = nits_to_pq(SDR_WHITE_NITS);
    if (source_peak_nits <= SDR_WHITE_NITS + 1e-3f) {
        return (tone_mapping){
            .curve = identity_tone_curve(),
            .max_pq = max_pq,
            .output_peak_nits = fmaxf(source_peak_nits, 1e-3f),
            .saturation = 1.0f,
        };
    }

    return (tone_mapping){
        .curve = spline_tone_curve(nits_to_pq(source_peak_nits), nits_to_pq(SDR_WHITE_NITS / SDR_CONTRAST), max_pq),
        .max_pq = max_pq,
        .output_peak_nits = SDR_WHITE_NITS,
        .saturation = TONEMAP_SATURATION,
    };
}

static float pq_to_nits(float pq) {
    const float p = powf(clampf(pq, 0.0f, 1.0f), 1.0f / PQ_M2);
    return PQ_MAX_NITS * powf(fmaxf(p - PQ_C1, 0.0f) / fmaxf(PQ_C2 - PQ_C3 * p, 1e-8f), 1.0f / PQ_M1);
}

static float dot3(const float a[3], const float b[3]) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static void hlg_to_pq(float peak_nits, float rgb[3]) {
    float scene[3];
    for (int i = 0; i < 3; ++i) {
        scene[i] = rgb[i] < 0.5f ? rgb[i] * rgb[i] / 3.0f : (expf((rgb[i] - HLG_C) / HLG_A) + HLG_B) / 12.0f;
    }

    const float luma = fmaxf(dot3(scene, BT2020_LUMA), 1e-6f);
    const float scale = peak_nits * powf(luma, HLG_SYSTEM_GAMMA - 1.0f);
    for (int i = 0; i < 3; ++i) {
        rgb[i] = nits_to_pq(scale * scene[i]);
    }
}

static float tone_curve_apply(const tone_curve *self, float pq) {
    const float x = pq - self->knee[0];
    if (x > 0.0f)
        return ((self->shape[1] * x + self->shape[2]) * x + self->knee[2]) * x + self->knee[1];
    return (self->shape[0] * x + self->knee[2]) * x + self->knee[1];
}

float linear_to_srgb(float value) {
    return value <= 0.0031308f ? value * 12.92f : 1.055f * powf(value, 1.0f / 2.4f) - 0.055f;
}

float tone_mapping_pq_to_linear(const tone_mapping *self, float pq) {
    const float mapped_pq = clampf(tone_curve_apply(&self->curve, pq), 0.0f, self->max_pq);
    return clampf(pq_to_nits(mapped_pq) / self->output_peak_nits, 0.0f, 1.0f);
}

void tone_mapping_linear_to_bt709(const tone_mapping *self, float linear[3]) {
    const float luma = dot3(linear, BT2020_LUMA);
    float saturated[3];
    for (int i = 0; i < 3; ++i) {
        saturated[i] = lerpf(luma, linear[i], self->saturation);
    }

    for (int i = 0; i < 3; ++i) {
        linear[i] = clampf(dot3(BT2020_TO_BT709[i], saturated), 0.0f, 1.0f);
    }
}

void tone_mapping_get_linear_to_bt709_matrix(const tone_mapping *self, float matrix[3][3]) {
    float saturation[3][3];
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            saturation[row][col] = (1.0f - self->saturation) * BT2020_LUMA[col] + (row == col ? self->saturation : 0.0f);
        }
    }

    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            matrix[row][col] = 0.0f;
            for (int i = 0; i < 3; ++i) {
                matrix[row][col] += BT2020_TO_BT709[row][i] * saturation[i][col];
            }
        }
    }
}

void hdr_to_sdr_apply(const hdr_to_sdr *self, float rgb[3]) {
    if (self->transfer == TRANSFER_SDR)
        return;

    for (int i = 0; i < 3; ++i) {
        rgb[i] = clampf(rgb[i], 0.0f, 1.0f);
    }
    if (self->transfer == TRANSFER_HLG)
        hlg_to_pq(self->peak_nits, rgb);

    for (int i = 0; i < 3; ++i) {
        rgb[i] = tone_mapping_pq_to_linear(&self->tone_mapping, rgb[i]);
    }

    tone_mapping_linear_to_bt709(&self->tone_mapping, rgb);
    for (int i = 0; i < 3; ++i) {
        rgb[i] = linear_to_srgb(rgb[i]);
    }
}
