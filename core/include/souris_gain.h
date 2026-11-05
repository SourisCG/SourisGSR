#ifndef SOURIS_GAIN_H
#define SOURIS_GAIN_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#if __has_include(<libavutil/samplefmt.h>)
#include <libavutil/samplefmt.h>
#else
enum AVSampleFormat {
    AV_SAMPLE_FMT_NONE = -1,
    AV_SAMPLE_FMT_U8,
    AV_SAMPLE_FMT_S16,
    AV_SAMPLE_FMT_S32,
    AV_SAMPLE_FMT_FLT,
    AV_SAMPLE_FMT_DBL,
    AV_SAMPLE_FMT_U8P,
    AV_SAMPLE_FMT_S16P,
    AV_SAMPLE_FMT_S32P,
    AV_SAMPLE_FMT_FLTP,
    AV_SAMPLE_FMT_DBLP,
    AV_SAMPLE_FMT_S64,
    AV_SAMPLE_FMT_S64P,
    AV_SAMPLE_FMT_NB
};
static inline int av_sample_fmt_is_planar(enum AVSampleFormat fmt) {
    return (fmt >= AV_SAMPLE_FMT_U8P && fmt <= AV_SAMPLE_FMT_DBLP) || fmt == AV_SAMPLE_FMT_S64P;
}
static inline enum AVSampleFormat av_get_packed_sample_fmt(enum AVSampleFormat fmt) {
    if(fmt >= AV_SAMPLE_FMT_U8P && fmt <= AV_SAMPLE_FMT_DBLP)
        return (enum AVSampleFormat)(fmt - AV_SAMPLE_FMT_U8P + AV_SAMPLE_FMT_U8);
    if(fmt == AV_SAMPLE_FMT_S64P) return AV_SAMPLE_FMT_S64;
    return fmt;
}
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* SourisGSR: recording-only volume modifier (0-200%, OBS style)
   and audio DSP (soft-clip limiter at -1 dBFS, voice-band noise suppression,
   and OBS-style stereo VU metering).
   Never touches the system mixer. */

#define SOURIS_VOLUME_MIN_PERCENT 0
#define SOURIS_VOLUME_DEFAULT_PERCENT 100
#define SOURIS_VOLUME_MAX_PERCENT 200

/* 0-200 -> 0.0f-2.0f linear gain. Clamps out of range. */
float souris_volume_percent_to_gain(int percent);

/* Convert a linear gain factor (0.0f .. 2.0f) back to a rounded percent (0..200). */
int souris_volume_gain_to_percent(float gain);

/* Convert a volume percent (0..200) to decibels (-60.0 .. +6.02 dB). */
float souris_volume_percent_to_db(int percent);

/* Convert a dB value (-60.0 .. +6.02 dB) back to a volume percent (0..200). */
int souris_volume_db_to_percent(float db);

/* Convert linear amplitude (0.0f .. 2.0f) to dBFS clamped to [-60.0f, 6.0f]. */
float souris_amplitude_to_dbfs(float amplitude);

/* Apply gain to interleaved buffers. */
void souris_gain_apply_u8(uint8_t *samples, size_t nb_samples_total, float gain);
void souris_gain_apply_s16(int16_t *samples, size_t nb_samples_total, float gain);
void souris_gain_apply_s32(int32_t *samples, size_t nb_samples_total, float gain);
void souris_gain_apply_s64(int64_t *samples, size_t nb_samples_total, float gain);
void souris_gain_apply_flt(float *samples, size_t nb_samples_total, float gain);
void souris_gain_apply_dbl(double *samples, size_t nb_samples_total, float gain);

/* Planar audio formats: data[ch] with nb_samples each. */
void souris_gain_apply_fltp(float **data, int nb_channels, int nb_samples, float gain);
void souris_gain_apply_dblp(double **data, int nb_channels, int nb_samples, float gain);
void souris_gain_apply_s16p(int16_t **data, int nb_channels, int nb_samples, float gain);
void souris_gain_apply_s32p(int32_t **data, int nb_channels, int nb_samples, float gain);

/* Generic format-dispatching helper that handles both interleaved and planar layouts. */
void souris_gain_apply_planes(uint8_t **planes, int num_channels, int nb_samples,
                              enum AVSampleFormat fmt, float gain);

/* Compute peak absolute amplitude of a frame normalized to [0.0f, 2.0f]. */
float souris_gain_frame_peak(uint8_t * const *planes, int num_channels, int nb_samples,
                             enum AVSampleFormat fmt);

/* Resolve the effective gain for one input (0..200% -> 0.0f..2.0f). */
float souris_resolve_gain(bool has_custom_volume, float custom_volume,
                          bool is_app, bool is_mic_device,
                          int mic_percent, int system_percent, int app_percent);

/* Heuristic: true if the device name looks like a mic/input. */
bool souris_device_name_is_mic(const char *name);

/* =========================================================================
 * Look-ahead / Soft-Knee Brickwall Limiter (Medal-style boost protection)
 * ========================================================================= */
#define SOURIS_LIMITER_DEFAULT_CEILING_DBFS (-1.0f)
#define SOURIS_LIMITER_DEFAULT_CEILING_LINEAR 0.891250938f
#define SOURIS_LIMITER_DEFAULT_KNEE_LINEAR 0.707945784f /* -3.0 dBFS */

typedef struct souris_limiter {
    float ceiling;       /* Linear ceiling, default 0.89125f (-1 dBFS) */
    float knee_start;    /* Soft-knee onset, default 0.70795f (-3 dBFS) */
    float envelope;      /* Smoothed gain reduction envelope */
    float attack_coeff;  /* Fast attack (~0.5 ms at 48 kHz) */
    float release_coeff; /* Smooth release (~60 ms at 48 kHz) */
    int sample_rate;
    bool enabled;
} souris_limiter_t;

void souris_limiter_init(souris_limiter_t *lim, int sample_rate);
void souris_limiter_set_ceiling_dbfs(souris_limiter_t *lim, float ceiling_dbfs);
float souris_limiter_process_sample(souris_limiter_t *lim, float x);

void souris_gain_and_limit_apply_planes(uint8_t **planes, int num_channels, int nb_samples,
                                        enum AVSampleFormat fmt, float gain,
                                        souris_limiter_t *lim);

/* =========================================================================
 * Self-contained Voice-Band Microphone Noise Suppression (Pure C)
 * ========================================================================= */
#define SOURIS_DENOISE_MAX_CHANNELS 8

typedef struct souris_denoise_biquad {
    float x1, x2;
    float y1, y2;
} souris_denoise_biquad_t;

typedef struct souris_denoise {
    int sample_rate;
    bool enabled;
    float b0, b1, b2, a1, a2;
    souris_denoise_biquad_t hpf[SOURIS_DENOISE_MAX_CHANNELS];
    float fast_env;
    float slow_noise_floor;
    float gate_gain;
    float strength;
} souris_denoise_t;

void souris_denoise_init(souris_denoise_t *dn, int sample_rate);
void souris_denoise_process_planes(souris_denoise_t *dn, uint8_t **planes,
                                   int num_channels, int nb_samples,
                                   enum AVSampleFormat fmt);

/* =========================================================================
 * OBS-Style Stereo Post-Fader VU Meter
 * ========================================================================= */
#define SOURIS_VU_MIN_DBFS (-60.0f)
#define SOURIS_VU_YELLOW_DBFS (-20.0f)
#define SOURIS_VU_RED_DBFS (-9.0f)
#define SOURIS_VU_CLIP_LINEAR 0.988553f /* -0.1 dBFS */
#define SOURIS_VU_PEAK_HOLD_MS 1500

typedef struct souris_vu_reading {
    int channels;
    float peak_l;
    float peak_r;
    float rms_l;
    float rms_r;
    float peak_hold_l;
    float peak_hold_r;
    float dbfs_peak_l;
    float dbfs_peak_r;
    float dbfs_rms_l;
    float dbfs_rms_r;
    float dbfs_hold_l;
    float dbfs_hold_r;
    bool clipping;
} souris_vu_reading_t;

typedef struct souris_vu_meter {
    souris_vu_reading_t current;
    int64_t hold_timestamp_l_ms;
    int64_t hold_timestamp_r_ms;
    int64_t clip_timestamp_ms;
    int64_t last_update_ms;
} souris_vu_meter_t;

void souris_vu_meter_init(souris_vu_meter_t *meter);
void souris_vu_meter_update_planes(souris_vu_meter_t *meter,
                                   uint8_t * const *planes,
                                   int num_channels, int nb_samples,
                                   enum AVSampleFormat fmt,
                                   int64_t now_ms,
                                   souris_vu_reading_t *out_reading);

#ifdef __cplusplus
}
#endif

#endif /* SOURIS_GAIN_H */
