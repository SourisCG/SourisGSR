#include "../include/souris_gain.h"
#include <math.h>
#include <string.h>
#ifndef _WIN32
#include <strings.h>
#else
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

float souris_volume_percent_to_gain(int percent) {
    if(percent <= SOURIS_VOLUME_MIN_PERCENT)
        return 0.0f;
    if(percent >= SOURIS_VOLUME_MAX_PERCENT)
        return (float)SOURIS_VOLUME_MAX_PERCENT / 100.0f;
    return (float)percent / 100.0f;
}

int souris_volume_gain_to_percent(float gain) {
    if(!(gain > 0.0f))
        return 0;
    const float max_gain = (float)SOURIS_VOLUME_MAX_PERCENT / 100.0f;
    if(gain >= max_gain)
        return SOURIS_VOLUME_MAX_PERCENT;
    return (int)(gain * 100.0f + 0.5f);
}

float souris_volume_percent_to_db(int percent) {
    float g = souris_volume_percent_to_gain(percent);
    if(g <= 0.001f)
        return SOURIS_VU_MIN_DBFS;
    float db = 20.0f * log10f(g);
    if(db < SOURIS_VU_MIN_DBFS)
        db = SOURIS_VU_MIN_DBFS;
    return db;
}

int souris_volume_db_to_percent(float db) {
    if(db <= SOURIS_VU_MIN_DBFS)
        return 0;
    float g = powf(10.0f, db / 20.0f);
    return souris_volume_gain_to_percent(g);
}

float souris_amplitude_to_dbfs(float amplitude) {
    if(!(amplitude > 0.001f))
        return SOURIS_VU_MIN_DBFS;
    float db = 20.0f * log10f(amplitude);
    if(db < SOURIS_VU_MIN_DBFS)
        return SOURIS_VU_MIN_DBFS;
    if(db > 6.0f)
        return 6.0f;
    return db;
}

static inline float clampf_unit(float v) {
    if(v > 1.0f) return 1.0f;
    if(v < -1.0f) return -1.0f;
    return v;
}

static inline double clampd_unit(double v) {
    if(v > 1.0) return 1.0;
    if(v < -1.0) return -1.0;
    return v;
}

void souris_gain_apply_u8(uint8_t *data, size_t samples, float gain) {
    if(!data || gain == 1.0f)
        return;
    if(gain <= 0.0f) {
        memset(data, 128, samples);
        return;
    }
    for(size_t i = 0; i < samples; ++i) {
        float centered = ((float)data[i] - 128.0f) * gain;
        float v = centered + 128.0f;
        if(v < 0.0f) v = 0.0f;
        else if(v > 255.0f) v = 255.0f;
        data[i] = (uint8_t)(v + 0.5f);
    }
}

void souris_gain_apply_s16(int16_t *data, size_t samples, float gain) {
    if(!data || gain == 1.0f)
        return;
    if(gain <= 0.0f) {
        memset(data, 0, samples * sizeof(int16_t));
        return;
    }
    for(size_t i = 0; i < samples; ++i) {
        float v = (float)data[i] * gain;
        if(v > 32767.0f) v = 32767.0f;
        else if(v < -32768.0f) v = -32768.0f;
        data[i] = (int16_t)lrintf(v);
    }
}

void souris_gain_apply_s32(int32_t *data, size_t samples, float gain) {
    if(!data || gain == 1.0f)
        return;
    if(gain <= 0.0f) {
        memset(data, 0, samples * sizeof(int32_t));
        return;
    }
    const double g = (double)gain;
    for(size_t i = 0; i < samples; ++i) {
        double v = (double)data[i] * g;
        if(v > 2147483647.0) v = 2147483647.0;
        else if(v < -2147483648.0) v = -2147483648.0;
        data[i] = (int32_t)llround(v);
    }
}

void souris_gain_apply_s64(int64_t *data, size_t samples, float gain) {
    if(!data || gain == 1.0f)
        return;
    if(gain <= 0.0f) {
        memset(data, 0, samples * sizeof(int64_t));
        return;
    }
    const double g = (double)gain;
    for(size_t i = 0; i < samples; ++i) {
        double v = (double)data[i] * g;
        if(v >= 9223372036854775807.0)
            data[i] = INT64_MAX;
        else if(v <= -9223372036854775808.0)
            data[i] = INT64_MIN;
        else
            data[i] = (int64_t)v;
    }
}

void souris_gain_apply_flt(float *data, size_t samples, float gain) {
    if(!data || gain == 1.0f)
        return;
    if(gain <= 0.0f) {
        memset(data, 0, samples * sizeof(float));
        return;
    }
    for(size_t i = 0; i < samples; ++i) {
        data[i] = clampf_unit(data[i] * gain);
    }
}

void souris_gain_apply_dbl(double *data, size_t samples, float gain) {
    if(!data || gain == 1.0f)
        return;
    if(gain <= 0.0f) {
        memset(data, 0, samples * sizeof(double));
        return;
    }
    const double g = (double)gain;
    for(size_t i = 0; i < samples; ++i) {
        data[i] = clampd_unit(data[i] * g);
    }
}

void souris_gain_apply_fltp(float **data, int nb_channels, int nb_samples, float gain) {
    if(!data || gain == 1.0f || nb_channels <= 0 || nb_samples <= 0)
        return;
    for(int ch = 0; ch < nb_channels; ++ch) {
        if(data[ch])
            souris_gain_apply_flt(data[ch], (size_t)nb_samples, gain);
    }
}

void souris_gain_apply_dblp(double **data, int nb_channels, int nb_samples, float gain) {
    if(!data || gain == 1.0f || nb_channels <= 0 || nb_samples <= 0)
        return;
    for(int ch = 0; ch < nb_channels; ++ch) {
        if(data[ch])
            souris_gain_apply_dbl(data[ch], (size_t)nb_samples, gain);
    }
}

void souris_gain_apply_s16p(int16_t **data, int nb_channels, int nb_samples, float gain) {
    if(!data || gain == 1.0f || nb_channels <= 0 || nb_samples <= 0)
        return;
    for(int ch = 0; ch < nb_channels; ++ch) {
        if(data[ch])
            souris_gain_apply_s16(data[ch], (size_t)nb_samples, gain);
    }
}

void souris_gain_apply_s32p(int32_t **data, int nb_channels, int nb_samples, float gain) {
    if(!data || gain == 1.0f || nb_channels <= 0 || nb_samples <= 0)
        return;
    for(int ch = 0; ch < nb_channels; ++ch) {
        if(data[ch])
            souris_gain_apply_s32(data[ch], (size_t)nb_samples, gain);
    }
}

static void apply_single_plane(uint8_t *plane, size_t count, enum AVSampleFormat fmt, float gain) {
    switch(av_get_packed_sample_fmt(fmt)) {
        case AV_SAMPLE_FMT_U8:  souris_gain_apply_u8(plane, count, gain); break;
        case AV_SAMPLE_FMT_S16: souris_gain_apply_s16((int16_t*)plane, count, gain); break;
        case AV_SAMPLE_FMT_S32: souris_gain_apply_s32((int32_t*)plane, count, gain); break;
        case AV_SAMPLE_FMT_S64: souris_gain_apply_s64((int64_t*)plane, count, gain); break;
        case AV_SAMPLE_FMT_FLT: souris_gain_apply_flt((float*)plane, count, gain); break;
        case AV_SAMPLE_FMT_DBL: souris_gain_apply_dbl((double*)plane, count, gain); break;
        default: break;
    }
}

void souris_gain_apply_planes(uint8_t **planes, int num_channels, int nb_samples,
                              enum AVSampleFormat fmt, float gain) {
    if(!planes || num_channels <= 0 || nb_samples <= 0 || gain == 1.0f)
        return;

    if(av_sample_fmt_is_planar(fmt)) {
        for(int ch = 0; ch < num_channels; ++ch) {
            if(planes[ch])
                apply_single_plane(planes[ch], (size_t)nb_samples, fmt, gain);
        }
    } else {
        if(planes[0])
            apply_single_plane(planes[0], (size_t)nb_samples * (size_t)num_channels, fmt, gain);
    }
}

static float plane_peak(const uint8_t *plane, size_t count, enum AVSampleFormat packed_fmt) {
    if(!plane || count == 0)
        return 0.0f;
    float peak = 0.0f;
    switch(packed_fmt) {
        case AV_SAMPLE_FMT_U8: {
            for(size_t i = 0; i < count; ++i) {
                float v = fabsf(((float)plane[i] - 128.0f) / 128.0f);
                if(v > peak) peak = v;
            }
            break;
        }
        case AV_SAMPLE_FMT_S16: {
            const int16_t *p = (const int16_t*)plane;
            for(size_t i = 0; i < count; ++i) {
                float v = fabsf((float)p[i] / 32768.0f);
                if(v > peak) peak = v;
            }
            break;
        }
        case AV_SAMPLE_FMT_S32: {
            const int32_t *p = (const int32_t*)plane;
            for(size_t i = 0; i < count; ++i) {
                float v = (float)(fabs((double)p[i]) / 2147483648.0);
                if(v > peak) peak = v;
            }
            break;
        }
        case AV_SAMPLE_FMT_FLT: {
            const float *p = (const float*)plane;
            for(size_t i = 0; i < count; ++i) {
                float v = fabsf(p[i]);
                if(v > peak) peak = v;
            }
            break;
        }
        case AV_SAMPLE_FMT_DBL: {
            const double *p = (const double*)plane;
            for(size_t i = 0; i < count; ++i) {
                float v = (float)fabs(p[i]);
                if(v > peak) peak = v;
            }
            break;
        }
        default:
            break;
    }
    return peak > 2.0f ? 2.0f : peak;
}

float souris_gain_frame_peak(uint8_t * const *planes, int num_channels, int nb_samples,
                             enum AVSampleFormat fmt) {
    if(!planes || num_channels <= 0 || nb_samples <= 0)
        return 0.0f;
    const enum AVSampleFormat packed = av_get_packed_sample_fmt(fmt);
    if(av_sample_fmt_is_planar(fmt)) {
        float peak = 0.0f;
        for(int ch = 0; ch < num_channels; ++ch) {
            float p = plane_peak(planes[ch], (size_t)nb_samples, packed);
            if(p > peak) peak = p;
        }
        return peak;
    } else {
        return plane_peak(planes[0], (size_t)nb_samples * (size_t)num_channels, packed);
    }
}

static bool token_at(const char *hay, const char *tok) {
    size_t tlen = strlen(tok);
    const char *p = hay;
    while((p = strstr(p, tok)) != NULL) {
        bool left_ok = (p == hay) || (!((p[-1] >= 'a' && p[-1] <= 'z') || (p[-1] >= '0' && p[-1] <= '9') || p[-1] == '_'));
        if(left_ok)
            return true;
        p += tlen;
    }
    return false;
}

bool souris_device_name_is_mic(const char *name) {
    if(!name || !name[0])
        return false;
    if(strcasecmp(name, "default_input") == 0)
        return true;
    if(strcasecmp(name, "default_output") == 0)
        return false;
    /* Windows WASAPI endpoint ids: "{0.0.1." is a capture (mic) device and
       "{0.0.0." is a render (system output) device. */
    if(strncmp(name, "{0.0.1.", 7) == 0)
        return true;
    if(strncmp(name, "{0.0.0.", 7) == 0)
        return false;
    char lower[256];
    size_t i = 0;
    for(; name[i] && i < sizeof(lower) - 1; ++i) {
        char c = name[i];
        lower[i] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
    }
    lower[i] = '\0';
    if(token_at(lower, "input") || token_at(lower, "mic") || token_at(lower, "capture"))
        return true;
    return false;
}

float souris_resolve_gain(bool has_custom_volume, float custom_volume,
                          bool is_app, bool is_mic_device,
                          int mic_percent, int system_percent, int app_percent) {
    if(has_custom_volume) {
        if(custom_volume < 0.0f)
            custom_volume = 0.0f;
        if(custom_volume > 2.0f)
            custom_volume = 2.0f;
        return custom_volume;
    }
    if(is_app)
        return souris_volume_percent_to_gain(app_percent);
    if(is_mic_device)
        return souris_volume_percent_to_gain(mic_percent);
    return souris_volume_percent_to_gain(system_percent);
}

/* =========================================================================
 * Soft-Knee Limiter Implementation
 * ========================================================================= */

void souris_limiter_init(souris_limiter_t *lim, int sample_rate) {
    if(!lim)
        return;
    if(sample_rate <= 0)
        sample_rate = 48000;
    lim->sample_rate = sample_rate;
    lim->ceiling = SOURIS_LIMITER_DEFAULT_CEILING_LINEAR;
    lim->knee_start = SOURIS_LIMITER_DEFAULT_KNEE_LINEAR;
    lim->envelope = 1.0f;
    lim->attack_coeff = expf(-1.0f / (0.0005f * (float)sample_rate));
    lim->release_coeff = expf(-1.0f / (0.0600f * (float)sample_rate));
    lim->enabled = true;
}

void souris_limiter_set_ceiling_dbfs(souris_limiter_t *lim, float ceiling_dbfs) {
    if(!lim)
        return;
    if(ceiling_dbfs > -0.05f)
        ceiling_dbfs = -0.05f;
    if(ceiling_dbfs < -12.0f)
        ceiling_dbfs = -12.0f;
    lim->ceiling = powf(10.0f, ceiling_dbfs / 20.0f);
    lim->knee_start = lim->ceiling * 0.79432823f;
}

float souris_limiter_process_sample(souris_limiter_t *lim, float x) {
    if(!lim || !lim->enabled)
        return clampf_unit(x);

    const float ax = fabsf(x);
    const float ceiling = lim->ceiling;
    const float knee = lim->knee_start;

    float target_gain = 1.0f;
    if(ax > knee) {
        const float headroom = ceiling - knee;
        if(headroom > 1e-5f) {
            const float excess = (ax - knee) / headroom;
            const float compressed = knee + headroom * tanhf(excess);
            target_gain = compressed / ax;
        } else if(ax > ceiling) {
            target_gain = ceiling / ax;
        }
    }

    if(target_gain < lim->envelope) {
        lim->envelope = lim->attack_coeff * lim->envelope + (1.0f - lim->attack_coeff) * target_gain;
    } else {
        lim->envelope = lim->release_coeff * lim->envelope + (1.0f - lim->release_coeff) * target_gain;
    }

    float out = x * lim->envelope;
    if(out > ceiling)
        out = ceiling;
    else if(out < -ceiling)
        out = -ceiling;
    return out;
}

static inline float read_sample_normalized(const uint8_t *plane, size_t idx, enum AVSampleFormat packed) {
    switch(packed) {
        case AV_SAMPLE_FMT_U8:  return ((float)plane[idx] - 128.0f) / 128.0f;
        case AV_SAMPLE_FMT_S16: return (float)((const int16_t*)plane)[idx] / 32768.0f;
        case AV_SAMPLE_FMT_S32: return (float)((double)((const int32_t*)plane)[idx] / 2147483648.0);
        case AV_SAMPLE_FMT_S64: return (float)((double)((const int64_t*)plane)[idx] / 9223372036854775808.0);
        case AV_SAMPLE_FMT_FLT: return ((const float*)plane)[idx];
        case AV_SAMPLE_FMT_DBL: return (float)((const double*)plane)[idx];
        default: return 0.0f;
    }
}

static inline void write_sample_normalized(uint8_t *plane, size_t idx, enum AVSampleFormat packed, float v) {
    v = clampf_unit(v);
    switch(packed) {
        case AV_SAMPLE_FMT_U8: {
            float u = v * 127.0f + 128.0f;
            if(u < 0.0f) u = 0.0f;
            else if(u > 255.0f) u = 255.0f;
            plane[idx] = (uint8_t)(u + 0.5f);
            break;
        }
        case AV_SAMPLE_FMT_S16:
            ((int16_t*)plane)[idx] = (int16_t)lrintf(v * 32767.0f);
            break;
        case AV_SAMPLE_FMT_S32:
            ((int32_t*)plane)[idx] = (int32_t)llround((double)v * 2147483647.0);
            break;
        case AV_SAMPLE_FMT_S64:
            ((int64_t*)plane)[idx] = (int64_t)((double)v * 9223372036854775000.0);
            break;
        case AV_SAMPLE_FMT_FLT:
            ((float*)plane)[idx] = v;
            break;
        case AV_SAMPLE_FMT_DBL:
            ((double*)plane)[idx] = (double)v;
            break;
        default:
            break;
    }
}

void souris_gain_and_limit_apply_planes(uint8_t **planes, int num_channels, int nb_samples,
                                        enum AVSampleFormat fmt, float gain,
                                        souris_limiter_t *lim) {
    if(!planes || num_channels <= 0 || nb_samples <= 0)
        return;

    const bool use_limiter = (lim && lim->enabled && gain > 1.0f);
    if(!use_limiter) {
        souris_gain_apply_planes(planes, num_channels, nb_samples, fmt, gain);
        return;
    }

    const enum AVSampleFormat packed = av_get_packed_sample_fmt(fmt);
    const bool planar = av_sample_fmt_is_planar(fmt) != 0;

    for(int i = 0; i < nb_samples; ++i) {
        float frame_max = 0.0f;
        float ch_vals[SOURIS_DENOISE_MAX_CHANNELS];
        const int ch_limit = num_channels < SOURIS_DENOISE_MAX_CHANNELS ? num_channels : SOURIS_DENOISE_MAX_CHANNELS;

        for(int ch = 0; ch < ch_limit; ++ch) {
            const uint8_t *plane = planar ? planes[ch] : planes[0];
            if(!plane) {
                ch_vals[ch] = 0.0f;
                continue;
            }
            const size_t idx = planar ? (size_t)i : ((size_t)i * (size_t)num_channels + (size_t)ch);
            float v = read_sample_normalized(plane, idx, packed) * gain;
            ch_vals[ch] = v;
            float av = fabsf(v);
            if(av > frame_max)
                frame_max = av;
        }

        const float ceiling = lim->ceiling;
        const float knee = lim->knee_start;
        float target_gain = 1.0f;
        if(frame_max > knee) {
            const float headroom = ceiling - knee;
            if(headroom > 1e-5f) {
                const float excess = (frame_max - knee) / headroom;
                const float compressed = knee + headroom * tanhf(excess);
                target_gain = compressed / frame_max;
            } else if(frame_max > ceiling) {
                target_gain = ceiling / frame_max;
            }
        }

        if(target_gain < lim->envelope)
            lim->envelope = lim->attack_coeff * lim->envelope + (1.0f - lim->attack_coeff) * target_gain;
        else
            lim->envelope = lim->release_coeff * lim->envelope + (1.0f - lim->release_coeff) * target_gain;

        for(int ch = 0; ch < ch_limit; ++ch) {
            uint8_t *plane = planar ? planes[ch] : planes[0];
            if(!plane)
                continue;
            const size_t idx = planar ? (size_t)i : ((size_t)i * (size_t)num_channels + (size_t)ch);
            float out = ch_vals[ch] * lim->envelope;
            if(out > ceiling) out = ceiling;
            else if(out < -ceiling) out = -ceiling;
            write_sample_normalized(plane, idx, packed, out);
        }
    }
}

/* =========================================================================
 * Self-contained Voice-Band Microphone Noise Suppression
 * ========================================================================= */

void souris_denoise_init(souris_denoise_t *dn, int sample_rate) {
    if(!dn)
        return;
    memset(dn, 0, sizeof(*dn));
    if(sample_rate <= 0)
        sample_rate = 48000;
    dn->sample_rate = sample_rate;
    dn->enabled = false;
    dn->strength = 0.85f;
    dn->fast_env = 0.0f;
    dn->slow_noise_floor = 0.004f;
    dn->gate_gain = 1.0f;

    const float fc = 85.0f;
    const float w0 = 2.0f * (float)M_PI * fc / (float)sample_rate;
    const float cos_w0 = cosf(w0);
    const float sin_w0 = sinf(w0);
    const float alpha = sin_w0 / (2.0f * 0.70710678f);
    const float a0 = 1.0f + alpha;

    dn->b0 = ((1.0f + cos_w0) * 0.5f) / a0;
    dn->b1 = (-(1.0f + cos_w0)) / a0;
    dn->b2 = ((1.0f + cos_w0) * 0.5f) / a0;
    dn->a1 = (-2.0f * cos_w0) / a0;
    dn->a2 = (1.0f - alpha) / a0;
}

void souris_denoise_process_planes(souris_denoise_t *dn, uint8_t **planes,
                                   int num_channels, int nb_samples,
                                   enum AVSampleFormat fmt) {
    if(!dn || !dn->enabled || !planes || num_channels <= 0 || nb_samples <= 0)
        return;

    const enum AVSampleFormat packed = av_get_packed_sample_fmt(fmt);
    const bool planar = av_sample_fmt_is_planar(fmt) != 0;
    const int ch_limit = num_channels < SOURIS_DENOISE_MAX_CHANNELS ? num_channels : SOURIS_DENOISE_MAX_CHANNELS;

    const float env_attack = expf(-1.0f / (0.002f * (float)dn->sample_rate));
    const float env_release = expf(-1.0f / (0.040f * (float)dn->sample_rate));
    const float gate_attack = expf(-1.0f / (0.003f * (float)dn->sample_rate));
    const float gate_release = expf(-1.0f / (0.080f * (float)dn->sample_rate));

    for(int i = 0; i < nb_samples; ++i) {
        float filtered[SOURIS_DENOISE_MAX_CHANNELS];
        float frame_abs = 0.0f;

        for(int ch = 0; ch < ch_limit; ++ch) {
            const uint8_t *plane = planar ? planes[ch] : planes[0];
            if(!plane) {
                filtered[ch] = 0.0f;
                continue;
            }
            const size_t idx = planar ? (size_t)i : ((size_t)i * (size_t)num_channels + (size_t)ch);
            const float x = read_sample_normalized(plane, idx, packed);
            souris_denoise_biquad_t *bq = &dn->hpf[ch];
            const float y = dn->b0 * x + dn->b1 * bq->x1 + dn->b2 * bq->x2
                          - dn->a1 * bq->y1 - dn->a2 * bq->y2;
            bq->x2 = bq->x1;
            bq->x1 = x;
            bq->y2 = bq->y1;
            bq->y1 = y;
            filtered[ch] = y;
            const float ay = fabsf(y);
            if(ay > frame_abs)
                frame_abs = ay;
        }

        if(frame_abs > dn->fast_env)
            dn->fast_env = env_attack * dn->fast_env + (1.0f - env_attack) * frame_abs;
        else
            dn->fast_env = env_release * dn->fast_env + (1.0f - env_release) * frame_abs;

        if(dn->fast_env < dn->slow_noise_floor) {
            dn->slow_noise_floor = 0.995f * dn->slow_noise_floor + 0.005f * dn->fast_env;
        } else if(dn->fast_env < dn->slow_noise_floor * 2.5f) {
            dn->slow_noise_floor = 0.9998f * dn->slow_noise_floor + 0.0002f * dn->fast_env;
        }
        if(dn->slow_noise_floor < 0.0005f)
            dn->slow_noise_floor = 0.0005f;
        else if(dn->slow_noise_floor > 0.035f)
            dn->slow_noise_floor = 0.035f;

        const float threshold = dn->slow_noise_floor * 2.5f;
        const float min_gain = 1.0f - dn->strength;
        float target_gate = 1.0f;
        if(dn->fast_env < threshold && threshold > 1e-6f) {
            float ratio = dn->fast_env / threshold;
            float smooth = ratio * ratio * (3.0f - 2.0f * ratio);
            target_gate = min_gain + (1.0f - min_gain) * smooth;
        }

        if(target_gate > dn->gate_gain)
            dn->gate_gain = gate_attack * dn->gate_gain + (1.0f - gate_attack) * target_gate;
        else
            dn->gate_gain = gate_release * dn->gate_gain + (1.0f - gate_release) * target_gate;

        for(int ch = 0; ch < ch_limit; ++ch) {
            uint8_t *plane = planar ? planes[ch] : planes[0];
            if(!plane)
                continue;
            const size_t idx = planar ? (size_t)i : ((size_t)i * (size_t)num_channels + (size_t)ch);
            write_sample_normalized(plane, idx, packed, filtered[ch] * dn->gate_gain);
        }
    }
}

/* =========================================================================
 * OBS-Style Stereo Post-Fader VU Meter
 * ========================================================================= */

void souris_vu_meter_init(souris_vu_meter_t *meter) {
    if(!meter)
        return;
    memset(meter, 0, sizeof(*meter));
    meter->current.dbfs_peak_l = SOURIS_VU_MIN_DBFS;
    meter->current.dbfs_peak_r = SOURIS_VU_MIN_DBFS;
    meter->current.dbfs_rms_l = SOURIS_VU_MIN_DBFS;
    meter->current.dbfs_rms_r = SOURIS_VU_MIN_DBFS;
    meter->current.dbfs_hold_l = SOURIS_VU_MIN_DBFS;
    meter->current.dbfs_hold_r = SOURIS_VU_MIN_DBFS;
}

void souris_vu_meter_update_planes(souris_vu_meter_t *meter,
                                   uint8_t * const *planes,
                                   int num_channels, int nb_samples,
                                   enum AVSampleFormat fmt,
                                   int64_t now_ms,
                                   souris_vu_reading_t *out_reading) {
    if(!meter)
        return;

    if(now_ms <= 0) {
        int64_t step_ms = nb_samples > 0 ? (int64_t)((nb_samples * 1000) / 48000) : 20;
        if(step_ms <= 0) step_ms = 10;
        now_ms = meter->last_update_ms + step_ms;
    }
    const int64_t dt_ms = (meter->last_update_ms > 0 && now_ms > meter->last_update_ms)
                        ? (now_ms - meter->last_update_ms)
                        : 20;
    meter->last_update_ms = now_ms;

    float peak_l = 0.0f, peak_r = 0.0f;
    double sum_sq_l = 0.0, sum_sq_r = 0.0;

    if(planes && num_channels > 0 && nb_samples > 0) {
        const enum AVSampleFormat packed = av_get_packed_sample_fmt(fmt);
        const bool planar = av_sample_fmt_is_planar(fmt) != 0;
        const int ch_r = num_channels > 1 ? 1 : 0;

        for(int i = 0; i < nb_samples; ++i) {
            const uint8_t *plane_l = planar ? planes[0] : planes[0];
            const uint8_t *plane_r = planar ? planes[ch_r] : planes[0];
            const size_t idx_l = planar ? (size_t)i : ((size_t)i * (size_t)num_channels);
            const size_t idx_r = planar ? (size_t)i : ((size_t)i * (size_t)num_channels + (size_t)ch_r);

            const float sl = plane_l ? read_sample_normalized(plane_l, idx_l, packed) : 0.0f;
            const float sr = plane_r ? read_sample_normalized(plane_r, idx_r, packed) : sl;

            const float al = fabsf(sl);
            const float ar = fabsf(sr);
            if(al > peak_l) peak_l = al;
            if(ar > peak_r) peak_r = ar;
            sum_sq_l += (double)sl * (double)sl;
            sum_sq_r += (double)sr * (double)sr;
        }
    }

    const float rms_l = nb_samples > 0 ? sqrtf((float)(sum_sq_l / (double)nb_samples)) : 0.0f;
    const float rms_r = nb_samples > 0 ? sqrtf((float)(sum_sq_r / (double)nb_samples)) : 0.0f;

    const float decay = powf(0.25f, (float)dt_ms / 300.0f);
    if(peak_l < meter->current.peak_l * decay)
        peak_l = meter->current.peak_l * decay;
    if(peak_r < meter->current.peak_r * decay)
        peak_r = meter->current.peak_r * decay;

    if(peak_l >= meter->current.peak_hold_l) {
        meter->current.peak_hold_l = peak_l;
        meter->hold_timestamp_l_ms = now_ms;
    } else if(now_ms - meter->hold_timestamp_l_ms >= SOURIS_VU_PEAK_HOLD_MS) {
        const float hold_decay = powf(0.1f, (float)dt_ms / 1000.0f);
        meter->current.peak_hold_l *= hold_decay;
        if(meter->current.peak_hold_l < peak_l)
            meter->current.peak_hold_l = peak_l;
    }

    if(peak_r >= meter->current.peak_hold_r) {
        meter->current.peak_hold_r = peak_r;
        meter->hold_timestamp_r_ms = now_ms;
    } else if(now_ms - meter->hold_timestamp_r_ms >= SOURIS_VU_PEAK_HOLD_MS) {
        const float hold_decay = powf(0.1f, (float)dt_ms / 1000.0f);
        meter->current.peak_hold_r *= hold_decay;
        if(meter->current.peak_hold_r < peak_r)
            meter->current.peak_hold_r = peak_r;
    }

    if(peak_l >= SOURIS_VU_CLIP_LINEAR || peak_r >= SOURIS_VU_CLIP_LINEAR) {
        meter->clip_timestamp_ms = now_ms;
        meter->current.clipping = true;
    } else if(now_ms - meter->clip_timestamp_ms >= SOURIS_VU_PEAK_HOLD_MS) {
        meter->current.clipping = false;
    }

    meter->current.channels = num_channels > 1 ? 2 : 1;
    meter->current.peak_l = peak_l;
    meter->current.peak_r = peak_r;
    meter->current.rms_l = rms_l;
    meter->current.rms_r = rms_r;
    meter->current.dbfs_peak_l = souris_amplitude_to_dbfs(peak_l);
    meter->current.dbfs_peak_r = souris_amplitude_to_dbfs(peak_r);
    meter->current.dbfs_rms_l = souris_amplitude_to_dbfs(rms_l);
    meter->current.dbfs_rms_r = souris_amplitude_to_dbfs(rms_r);
    meter->current.dbfs_hold_l = souris_amplitude_to_dbfs(meter->current.peak_hold_l);
    meter->current.dbfs_hold_r = souris_amplitude_to_dbfs(meter->current.peak_hold_r);

    if(out_reading)
        *out_reading = meter->current;
}
