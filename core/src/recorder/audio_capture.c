#include "../../include/recorder/audio_capture.h"
#include "../../include/recorder/error.h"
#include "../../include/recorder/audio_codec.h"
#include "../../include/recorder/audio_resampler.h"
#include "../../include/utils.h"
#include "../../include/log.h"
#include "../../include/souris_gain.h"

#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>

#include <libavutil/opt.h>
#include <libavutil/time.h>
#include <libavutil/samplefmt.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>

#define AUDIO_MAX_MISSING_FRAMES_WITHOUT_DATA 5
#define AUDIO_MAX_EXCESS_FRAMES 3

/* SourisGSR VU peak 0-1 from a converted frame (gain already applied). */
static float souris_frame_peak(const AVFrame *frame, const AVCodecContext *cc) {
    if(!frame || !cc)
        return 0.0f;
    const int nb_samples = frame->nb_samples;
#if LIBAVUTIL_VERSION_MAJOR >= 59
    const int nb_channels = cc->ch_layout.nb_channels;
#else
    const int nb_channels = cc->channels;
#endif
    if(nb_samples <= 0 || nb_channels <= 0)
        return 0.0f;
    float peak = 0.0f;
    const size_t total = (size_t)nb_samples * (size_t)nb_channels;
    switch(cc->sample_fmt) {
        case AV_SAMPLE_FMT_U8:
            for(size_t i = 0; i < total; ++i) {
                float v = fabsf(((float)frame->data[0][i] - 128.0f) / 128.0f);
                if(v > peak) peak = v;
            }
            break;
        case AV_SAMPLE_FMT_S16: {
            const int16_t *s = (const int16_t*)frame->data[0];
            for(size_t i = 0; i < total; ++i) {
                float v = fabsf((float)s[i] / 32768.0f);
                if(v > peak) peak = v;
            }
            break;
        }
        case AV_SAMPLE_FMT_S32: {
            const int32_t *s = (const int32_t*)frame->data[0];
            for(size_t i = 0; i < total; ++i) {
                float v = (float)fabs((double)s[i] / 2147483648.0);
                if(v > peak) peak = v;
            }
            break;
        }
        case AV_SAMPLE_FMT_S64: {
            const int64_t *s = (const int64_t*)frame->data[0];
            for(size_t i = 0; i < total; ++i) {
                float v = (float)fabs((double)s[i] / 9223372036854775808.0);
                if(v > peak) peak = v;
            }
            break;
        }
        case AV_SAMPLE_FMT_FLT: {
            const float *s = (const float*)frame->data[0];
            for(size_t i = 0; i < total; ++i) {
                float v = fabsf(s[i]);
                if(v > peak) peak = v;
            }
            break;
        }
        case AV_SAMPLE_FMT_DBL: {
            const double *s = (const double*)frame->data[0];
            for(size_t i = 0; i < total; ++i) {
                float v = (float)fabs(s[i]);
                if(v > peak) peak = v;
            }
            break;
        }
        case AV_SAMPLE_FMT_FLTP:
            for(int ch = 0; ch < nb_channels; ++ch) {
                const float *s = (const float*)frame->data[ch];
                if(!s) continue;
                for(int n = 0; n < nb_samples; ++n) {
                    float v = fabsf(s[n]);
                    if(v > peak) peak = v;
                }
            }
            break;
        default:
            break;
    }
    if(peak > 1.0f) peak = 1.0f;
    return peak;
}

/* Reads the absolute normalized value of one sample from a packed or planar
   plane. |packed_fmt| must be a packed format (see av_get_packed_sample_fmt). */
static inline float souris_sample_abs_at(const uint8_t *plane, size_t idx, enum AVSampleFormat packed_fmt) {
    switch(packed_fmt) {
        case AV_SAMPLE_FMT_U8:
            return fabsf(((float)plane[idx] - 128.0f) / 128.0f);
        case AV_SAMPLE_FMT_S16:
            return fabsf((float)((const int16_t*)plane)[idx] / 32768.0f);
        case AV_SAMPLE_FMT_S32:
            return (float)fabs((double)((const int32_t*)plane)[idx] / 2147483648.0);
        case AV_SAMPLE_FMT_S64:
            return (float)fabs((double)((const int64_t*)plane)[idx] / 9223372036854775808.0);
        case AV_SAMPLE_FMT_FLT:
            return fabsf(((const float*)plane)[idx]);
        case AV_SAMPLE_FMT_DBL:
            return (float)fabs(((const double*)plane)[idx]);
        default:
            return 0.0f;
    }
}

/* SourisGSR: independent stereo L/R peaks (0-1) from a converted frame. */
static void souris_frame_peak_lr(const AVFrame *frame, const AVCodecContext *cc, float *out_l, float *out_r) {
    float peak_l = 0.0f;
    float peak_r = 0.0f;
    *out_l = 0.0f;
    *out_r = 0.0f;
    if(!frame || !cc)
        return;

    const int nb_samples = frame->nb_samples;
#if LIBAVUTIL_VERSION_MAJOR >= 59
    const int nb_channels = cc->ch_layout.nb_channels;
#else
    const int nb_channels = cc->channels;
#endif
    if(nb_samples <= 0 || nb_channels <= 0)
        return;

    const int ch_r = nb_channels > 1 ? 1 : 0;
    const enum AVSampleFormat packed = av_get_packed_sample_fmt(cc->sample_fmt);

    if(av_sample_fmt_is_planar(cc->sample_fmt)) {
        const uint8_t *plane_l = frame->data[0];
        const uint8_t *plane_r = frame->data[ch_r];
        for(int n = 0; n < nb_samples; ++n) {
            if(plane_l) {
                float v = souris_sample_abs_at(plane_l, (size_t)n, packed);
                if(v > peak_l) peak_l = v;
            }
            if(plane_r) {
                float v = souris_sample_abs_at(plane_r, (size_t)n, packed);
                if(v > peak_r) peak_r = v;
            }
        }
    } else {
        const uint8_t *plane = frame->data[0];
        if(plane) {
            for(int n = 0; n < nb_samples; ++n) {
                const size_t base = (size_t)n * (size_t)nb_channels;
                float vl = souris_sample_abs_at(plane, base, packed);
                float vr = souris_sample_abs_at(plane, base + (size_t)ch_r, packed);
                if(vl > peak_l) peak_l = vl;
                if(vr > peak_r) peak_r = vr;
            }
        }
    }

    *out_l = peak_l > 1.0f ? 1.0f : peak_l;
    *out_r = peak_r > 1.0f ? 1.0f : peak_r;
}

/* SourisGSR: update a per-bus atomic peak with a gentle decay, mirroring the
   existing overall level meter so UIs don't flicker at zero. */
static void souris_atomic_peak_update(_Atomic float *dst, float peak) {
    const float cur = atomic_load(dst);
    if(peak > cur)
        atomic_store(dst, peak);
    else
        atomic_store(dst, cur * 0.95f + peak * 0.05f);
}

/* SourisGSR: apply recording-only gain to the converted AVFrame.
   Supports U8/S16/S32/S64/FLT/DBL (interleaved) and S16P/S32P/FLTP/DBLP
   (planar). 1.0 = no-op. Unknown formats log once and skip. */
static void souris_apply_gain_to_frame(AVFrame *frame, AVCodecContext *cc, float gain) {
    if(!frame || !cc || gain == 1.0f)
        return;
    const int nb_samples = frame->nb_samples;
#if LIBAVUTIL_VERSION_MAJOR >= 59
    const int nb_channels = cc->ch_layout.nb_channels;
#else
    const int nb_channels = cc->channels;
#endif
    if(nb_samples <= 0 || nb_channels <= 0)
        return;
    switch(cc->sample_fmt) {
        case AV_SAMPLE_FMT_U8:
            souris_gain_apply_u8(frame->data[0], (size_t)nb_samples * (size_t)nb_channels, gain);
            break;
        case AV_SAMPLE_FMT_S16:
            souris_gain_apply_s16((int16_t*)frame->data[0], (size_t)nb_samples * (size_t)nb_channels, gain);
            break;
        case AV_SAMPLE_FMT_S32:
            souris_gain_apply_s32((int32_t*)frame->data[0], (size_t)nb_samples * (size_t)nb_channels, gain);
            break;
        case AV_SAMPLE_FMT_S64:
            souris_gain_apply_s64((int64_t*)frame->data[0], (size_t)nb_samples * (size_t)nb_channels, gain);
            break;
        case AV_SAMPLE_FMT_FLT:
            souris_gain_apply_flt((float*)frame->data[0], (size_t)nb_samples * (size_t)nb_channels, gain);
            break;
        case AV_SAMPLE_FMT_DBL:
            souris_gain_apply_dbl((double*)frame->data[0], (size_t)nb_samples * (size_t)nb_channels, gain);
            break;
        case AV_SAMPLE_FMT_U8P:
            for(int ch = 0; ch < nb_channels; ++ch)
                souris_gain_apply_u8(frame->data[ch], (size_t)nb_samples, gain);
            break;
        case AV_SAMPLE_FMT_S16P:
            souris_gain_apply_s16p((int16_t**)frame->data, nb_channels, nb_samples, gain);
            break;
        case AV_SAMPLE_FMT_S32P:
            souris_gain_apply_s32p((int32_t**)frame->data, nb_channels, nb_samples, gain);
            break;
        case AV_SAMPLE_FMT_FLTP:
            souris_gain_apply_fltp((float**)frame->data, nb_channels, nb_samples, gain);
            break;
        case AV_SAMPLE_FMT_S64P:
            for(int ch = 0; ch < nb_channels; ++ch)
                souris_gain_apply_s64((int64_t*)frame->data[ch], (size_t)nb_samples, gain);
            break;
        case AV_SAMPLE_FMT_DBLP:
            souris_gain_apply_dblp((double**)frame->data, nb_channels, nb_samples, gain);
            break;
        default: {
            static int warned = 0;
            if(!warned) {
                gsr_log(GSR_LOG_LEVEL_WARNING, "souris gain: unsupported sample_fmt %d, volume ignored for this track", (int)cc->sample_fmt);
                warned = 1;
            }
            break;
        }
    }
}

int gsr_audio_init_filter_graph(AVCodecContext *audio_codec_context, AVFilterGraph **graph, AVFilterContext **sink, AVFilterContext **src_filter_ctx, size_t num_sources) {
    char ch_layout[64];
    int err = 0;
    ch_layout[0] = '\0';

    // C89-style variable declaration to
    // avoid problems because of goto
    AVFilterGraph* filter_graph = NULL;
    AVFilterContext* mix_ctx = NULL;

    const AVFilter* mix_filter = NULL;
    const AVFilter* abuffersink = NULL;
    AVFilterContext* abuffersink_ctx = NULL;
    char args[512] = { 0 };
#if LIBAVFILTER_VERSION_INT >= AV_VERSION_INT(7, 107, 100)
    bool normalize = false;
#endif

    filter_graph = avfilter_graph_alloc();
    if (!filter_graph) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "Unable to create filter graph");
        err = AVERROR(ENOMEM);
        goto fail;
    }

    for(size_t i = 0; i < num_sources; ++i) {
        const AVFilter *abuffer = avfilter_get_by_name("abuffer");
        if (!abuffer) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "Could not find the abuffer filter");
            err = AVERROR_FILTER_NOT_FOUND;
            goto fail;
        }

        AVFilterContext *abuffer_ctx = avfilter_graph_alloc_filter(filter_graph, abuffer, NULL);
        if (!abuffer_ctx) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "Could not allocate the abuffer instance");
            err = AVERROR(ENOMEM);
            goto fail;
        }

        #if LIBAVCODEC_VERSION_MAJOR < 60
        av_get_channel_layout_string(ch_layout, sizeof(ch_layout), 0, AV_CH_LAYOUT_STEREO);
        #else
        av_channel_layout_describe(&audio_codec_context->ch_layout, ch_layout, sizeof(ch_layout));
        #endif
        av_opt_set    (abuffer_ctx, "channel_layout", ch_layout,                                               AV_OPT_SEARCH_CHILDREN);
        av_opt_set    (abuffer_ctx, "sample_fmt",     av_get_sample_fmt_name(audio_codec_context->sample_fmt), AV_OPT_SEARCH_CHILDREN);
        av_opt_set_q  (abuffer_ctx, "time_base",      audio_codec_context->time_base,                          AV_OPT_SEARCH_CHILDREN);
        av_opt_set_int(abuffer_ctx, "sample_rate",    audio_codec_context->sample_rate,                        AV_OPT_SEARCH_CHILDREN);
        av_opt_set_int(abuffer_ctx, "bit_rate",       audio_codec_context->bit_rate,                           AV_OPT_SEARCH_CHILDREN);

        err = avfilter_init_str(abuffer_ctx, NULL);
        if (err < 0) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "Could not initialize the abuffer filter");
            goto fail;
        }

        src_filter_ctx[i] = abuffer_ctx;
    }

    mix_filter = avfilter_get_by_name("amix");
    if (!mix_filter) {
        av_log(NULL, AV_LOG_ERROR, "Could not find the mix filter.\n");
        err = AVERROR_FILTER_NOT_FOUND;
        goto fail;
    }

#if LIBAVFILTER_VERSION_INT >= AV_VERSION_INT(7, 107, 100)
    snprintf(args, sizeof(args), "inputs=%d:normalize=%s", (int)num_sources, normalize ? "true" : "false");
#else
    snprintf(args, sizeof(args), "inputs=%d", (int)num_sources);
    gsr_log(GSR_LOG_LEVEL_WARNING, "your ffmpeg version doesn't support disabling normalizing of mixed audio. Volume might be lower than expected");
#endif

    err = avfilter_graph_create_filter(&mix_ctx, mix_filter, "amix", args, NULL, filter_graph);
    if (err < 0) {
        av_log(NULL, AV_LOG_ERROR, "Cannot create audio amix filter\n");
        goto fail;
    }

    abuffersink = avfilter_get_by_name("abuffersink");
    if (!abuffersink) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "Could not find the abuffersink filter");
        err = AVERROR_FILTER_NOT_FOUND;
        goto fail;
    }

    abuffersink_ctx = avfilter_graph_alloc_filter(filter_graph, abuffersink, "sink");
    if (!abuffersink_ctx) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "Could not allocate the abuffersink instance");
        err = AVERROR(ENOMEM);
        goto fail;
    }

    err = avfilter_init_str(abuffersink_ctx, NULL);
    if (err < 0) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "Could not initialize the abuffersink instance");
        goto fail;
    }

    err = 0;
    for(size_t i = 0; i < num_sources; ++i) {
        AVFilterContext *src_ctx = src_filter_ctx[i];
        if (err >= 0)
            err = avfilter_link(src_ctx, 0, mix_ctx, i);
    }
    if (err >= 0)
        err = avfilter_link(mix_ctx, 0, abuffersink_ctx, 0);
    if (err < 0) {
        av_log(NULL, AV_LOG_ERROR, "Error connecting filters\n");
        goto fail;
    }

    err = avfilter_graph_config(filter_graph, NULL);
    if (err < 0) {
        av_log(NULL, AV_LOG_ERROR, "Error configuring the filter graph\n");
        goto fail;
    }

    /* Make sure the sink always outputs frames with the exact amount of samples the audio encoder wants,
       otherwise the audio encoder rejects the frame and that piece of audio is lost */
    av_buffersink_set_frame_size(abuffersink_ctx, audio_codec_context->frame_size);

    *graph = filter_graph;
    *sink = abuffersink_ctx;

    return 0;

fail:
    avfilter_graph_free(&filter_graph);
    memset(src_filter_ctx, 0, num_sources * sizeof(AVFilterContext*));  // possibly unnecessary?
    return err;
}

static void audio_device_send_frame(gsr_audio_capture *self, gsr_audio_track *track, gsr_audio_device_capture *device) {
    if(track->graph) {
        // TODO: av_buffersrc_add_frame
        if(av_buffersrc_write_frame(device->src_filter_ctx, device->frame) < 0)
            gsr_log(GSR_LOG_LEVEL_ERROR, "failed to add audio frame to filter");
    } else {
        if(avcodec_send_frame(track->codec_context, device->frame) >= 0) {
            // TODO: Move to separate thread because this could write to network (for example when livestreaming)
            gsr_encoder_receive_packets(self->encoder, track->codec_context, device->frame->pts, track->stream_index);
        } else {
            gsr_log(GSR_LOG_LEVEL_ERROR, "Failed to encode audio");
        }
        track->pts += track->codec_context->frame_size;
    }

    device->frame->pts += track->codec_context->frame_size;
}

static bool audio_device_send_resampled_frames(gsr_audio_capture *self, gsr_audio_track *track, gsr_audio_device_capture *device, gsr_audio_resampler *resampler) {
    while(gsr_audio_resampler_has_frame(resampler)) {
        // The frame has to be made writable again if the frame was already sent to the audio filter because the audio filter only references
        // the frame data instead of copying it. Without this the sent frames data would be overwritten with the new audio data.
        if(av_frame_make_writable(device->frame) < 0) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "Failed to make audio frame writable");
            return false;
        }

        if(!gsr_audio_resampler_read_frame(resampler, device->frame))
            return false;

        /* SourisGSR: recording-only DSP (denoiser for mic, limiter, gain). */
        {
#if LIBAVUTIL_VERSION_MAJOR >= 59
            const int nb_channels = track->codec_context->ch_layout.nb_channels;
#else
            const int nb_channels = track->codec_context->channels;
#endif
            const int nb_samples = device->frame->nb_samples > 0 ? device->frame->nb_samples : track->codec_context->frame_size;
            const enum AVSampleFormat fmt = track->codec_context->sample_fmt;

            if(device->denoise_enabled) {
                souris_denoise_process_planes(&device->denoise, (uint8_t**)device->frame->data,
                                              nb_channels, nb_samples, fmt);
            }

            if(device->limiter_enabled) {
                souris_gain_and_limit_apply_planes((uint8_t**)device->frame->data,
                                                   nb_channels, nb_samples, fmt,
                                                   atomic_load(&device->volume_gain),
                                                   &device->limiter);
            } else if(atomic_load(&device->volume_gain) != 1.0f) {
                souris_apply_gain_to_frame(device->frame, track->codec_context, atomic_load(&device->volume_gain));
            }
        }

        /* SourisGSR VU peak (post-gain, thread-safe, throttled by reader). */
        {
            const float peak = souris_frame_peak(device->frame, track->codec_context);
            float cur = atomic_load(&self->level);
            for(;;) {
                const float next = peak > cur ? peak : cur * 0.95f + peak * 0.05f;
                if(atomic_compare_exchange_weak(&self->level, &cur, next))
                    break;
            }
        }

        /* SourisGSR per-bus stereo L/R peaks (post-gain). */
        {
            float peak_l = 0.0f;
            float peak_r = 0.0f;
            souris_frame_peak_lr(device->frame, track->codec_context, &peak_l, &peak_r);
            if(device->audio_input.type == GSR_AUDIO_INPUT_TYPE_APPLICATION) {
                souris_atomic_peak_update(&self->app_level_l, peak_l);
                souris_atomic_peak_update(&self->app_level_r, peak_r);
            } else if(souris_device_name_is_mic(device->audio_input.name)) {
                souris_atomic_peak_update(&self->mic_level_l, peak_l);
                souris_atomic_peak_update(&self->mic_level_r, peak_r);
            } else {
                souris_atomic_peak_update(&self->system_level_l, peak_l);
                souris_atomic_peak_update(&self->system_level_r, peak_r);
            }
        }

        platform_mutex_lock(&self->filter_mutex);
        audio_device_send_frame(self, track, device);
        platform_mutex_unlock(&self->filter_mutex);
    }
    return true;
}

static int64_t audio_device_get_num_missing_frames(int64_t num_missing_samples, int frame_size, bool got_audio_data, bool has_sound_device) {
    int64_t num_missing_frames = num_missing_samples > 0 ? num_missing_samples / frame_size : 0;
    if(got_audio_data)
        num_missing_frames = num_missing_frames > 1 ? num_missing_frames - 1 : 0;

    if(!has_sound_device)
        return num_missing_frames < 1 ? 1 : num_missing_frames;

    if((num_missing_frames >= 1 && got_audio_data) || num_missing_frames >= AUDIO_MAX_MISSING_FRAMES_WITHOUT_DATA)
        return num_missing_frames;

    return 0;
}

static bool audio_device_write_silence(gsr_audio_resampler *resampler, const uint8_t *empty_audio, int frame_size, int64_t num_frames) {
    for(int64_t i = 0; i < num_frames; ++i) {
        if(!gsr_audio_resampler_write(resampler, empty_audio, frame_size))
            return false;
    }
    return true;
}

static void* audio_device_thread(void *userdata) {
    platform_mmcss_token mmcss = 0;
    platform_thread_begin_mmcss("Audio", &mmcss);
    const gsr_audio_device_thread_userdata *thread_userdata = userdata;
    gsr_audio_capture *self = thread_userdata->audio_capture;
    gsr_audio_track *track = thread_userdata->track;
    gsr_audio_device_capture *device = thread_userdata->device;
    gsr_recording_clock *clock = self->clock;
    const atomic_int *running = self->running;
    const bool has_sound_device = device->sound_device.handle != NULL;

    const int frame_size = track->codec_context->frame_size;
    const int sample_rate = track->codec_context->sample_rate;
    const double frame_duration_seconds = (double)frame_size / (double)sample_rate;
    const int64_t frame_duration_us = llround(frame_duration_seconds * 1000000.0);

    const enum AVSampleFormat sound_device_sample_format = audio_format_to_sample_format(audio_codec_context_get_audio_format(track->codec_context));
    gsr_audio_resampler resampler;
    if(!gsr_audio_resampler_init(&resampler, track->codec_context, sound_device_sample_format))
        return NULL;

    /* The sound device is opened before the recording starts, so it can contain old audio from before the recording started.
       Discard it so the recording doesn't start with old audio. */
    if(has_sound_device)
        sound_device_flush(&device->sound_device);

    while(atomic_load(running)) {
        void *sound_buffer;
        int sound_buffer_size = -1;
        double latency_seconds = 0.0;
        const double time_before_read_seconds = clock_get_monotonic_seconds();
        if(has_sound_device)
            sound_buffer_size = sound_device_read_next_chunk(&device->sound_device, &sound_buffer, frame_duration_seconds * 2.0, &latency_seconds);

        const bool got_audio_data = sound_buffer_size >= 0;
        const double this_audio_frame_time = gsr_recording_clock_get_time(clock) - latency_seconds;

        if(gsr_recording_clock_is_paused(clock)) {
            if(!has_sound_device)
                av_usleep(frame_duration_us);

            continue;
        }

        // Fucking hell is there a better way to do this? I JUST WANT TO KEEP VIDEO AND AUDIO SYNCED HOLY FUCK I WANT TO KILL MYSELF NOW.
        // THIS PIECE OF SHIT WANTS EMPTY FRAMES OTHERWISE VIDEO PLAYS TOO FAST TO KEEP UP WITH AUDIO OR THE AUDIO PLAYS TOO EARLY.
        // BUT WE CANT USE DELAYS TO GIVE DUMMY DATA BECAUSE PULSEAUDIO MIGHT GIVE AUDIO A BIG DELAYED!!!
        // This garbage is needed because we want to produce constant frame rate videos instead of variable frame rate
        // videos because bad software such as video editing software and VLC do not support variable frame rate software,
        // despite nvidia shadowplay and xbox game bar producing variable frame rate videos.
        // So we have to make sure we produce frames at the same relative rate as the video.
        // Fill the missing frames with silence. Duplicating the previous audio frame to fill the gap instead
        // sounds like a stutter and it's especially noticeable at the start of the recording when the audio device
        // hasn't started to deliver audio at a stable rate yet, which repeats the first audio frame multiple times.
        const double num_expected_samples = (this_audio_frame_time - gsr_recording_clock_get_start_time(clock)) * sample_rate;
        const int64_t num_missing_samples = (int64_t)floor(num_expected_samples) - gsr_audio_resampler_get_num_output_samples(&resampler);
        const int64_t num_missing_frames = audio_device_get_num_missing_frames(num_missing_samples, frame_size, got_audio_data, has_sound_device);
        if(!audio_device_write_silence(&resampler, self->empty_audio, frame_size, num_missing_frames))
            break;

        if(got_audio_data) {
            const double num_excess_samples = gsr_audio_resampler_get_num_output_samples(&resampler) - num_expected_samples;
            gsr_audio_resampler_compensate_drift(&resampler, num_excess_samples);
            const bool drop_audio = num_excess_samples >= frame_size * AUDIO_MAX_EXCESS_FRAMES;
            if(!drop_audio && !gsr_audio_resampler_write(&resampler, sound_buffer, frame_size))
                break;
        }

        if(!audio_device_send_resampled_frames(self, track, device, &resampler))
            break;

        if(!has_sound_device) {
            av_usleep(frame_duration_us);
        } else if(!got_audio_data) {
            // TODO: Maybe sleep for time_to_sleep_until_next_frame/4? for better latency
            const double time_to_read_seconds = clock_get_monotonic_seconds() - time_before_read_seconds;
            const double time_to_sleep_until_next_frame = frame_duration_seconds - time_to_read_seconds;
            if(time_to_sleep_until_next_frame > 0.0)
                av_usleep(time_to_sleep_until_next_frame * 1000ULL * 1000ULL);
        }
    }

    gsr_audio_resampler_deinit(&resampler);
    platform_thread_end_mmcss(&mmcss);
    return NULL;
}

static void audio_track_encode_filtered_frames(gsr_audio_capture *self, gsr_audio_track *track, AVFrame *aframe) {
    while(av_buffersink_get_frame(track->sink, aframe) >= 0) {
        aframe->pts = track->pts;
        if(avcodec_send_frame(track->codec_context, aframe) >= 0) {
            /* TODO: Move to separate thread because this could write to network (for example when livestreaming) */
            gsr_encoder_receive_packets(self->encoder, track->codec_context, aframe->pts, track->stream_index);
        } else {
            gsr_log(GSR_LOG_LEVEL_ERROR, "Failed to encode audio");
        }
        av_frame_unref(aframe);
        track->pts += track->codec_context->frame_size;
    }
}

static void* amix_thread(void *userdata) {
    platform_mmcss_token mmcss = 0;
    platform_thread_begin_mmcss("Audio", &mmcss);
    gsr_audio_capture *self = userdata;
    AVFrame *aframe = av_frame_alloc();
    while(atomic_load(self->running)) {
        platform_mutex_lock(&self->filter_mutex);
        for(size_t i = 0; i < self->num_tracks; ++i) {
            gsr_audio_track *track = &self->tracks[i];
            if(!track->sink)
                continue;

            audio_track_encode_filtered_frames(self, track, aframe);
        }
        platform_mutex_unlock(&self->filter_mutex);
        av_usleep(5 * 1000); /* 5 milliseconds */
    }
    av_frame_free(&aframe);
    platform_thread_end_mmcss(&mmcss);
    return NULL;
}

int gsr_audio_capture_init(gsr_audio_capture *self, gsr_encoder *encoder, gsr_recording_clock *clock, const atomic_int *running) {
    memset(self, 0, sizeof(*self));
    self->encoder = encoder;
    self->clock = clock;
    self->running = running;

    atomic_init(&self->level, 0.0f);
    atomic_init(&self->mic_level_l, 0.0f);
    atomic_init(&self->mic_level_r, 0.0f);
    atomic_init(&self->system_level_l, 0.0f);
    atomic_init(&self->system_level_r, 0.0f);
    atomic_init(&self->app_level_l, 0.0f);
    atomic_init(&self->app_level_r, 0.0f);

    platform_mutex_init(&self->filter_mutex);
    self->filter_mutex_initialized = true;

    return GSR_ERROR_OK;
}

void gsr_audio_capture_deinit(gsr_audio_capture *self) {
    gsr_audio_capture_join_threads(self);

    for(size_t i = 0; i < self->num_tracks; ++i) {
        gsr_audio_track_deinit(&self->tracks[i]);
    }

    if(self->tracks) {
        free(self->tracks);
        self->tracks = NULL;
    }
    self->num_tracks = 0;
    self->capacity_tracks = 0;

    if(self->empty_audio) {
        free(self->empty_audio);
        self->empty_audio = NULL;
    }

    if(self->filter_mutex_initialized) {
        platform_mutex_destroy(&self->filter_mutex);
        self->filter_mutex_initialized = false;
    }
}

bool gsr_audio_capture_add_track(gsr_audio_capture *self, const gsr_audio_track *track) {
    if(!gsr_array_ensure_capacity((void**)&self->tracks, self->num_tracks, &self->capacity_tracks, sizeof(gsr_audio_track)))
        return false;

    self->tracks[self->num_tracks] = *track;
    ++self->num_tracks;
    return true;
}

float gsr_audio_capture_get_level(const gsr_audio_capture *self) {
    if(!self)
        return 0.0f;
    float v = atomic_load(&self->level);
    if(v < 0.0f) v = 0.0f;
    if(v > 1.0f) v = 1.0f;
    return v;
}

void gsr_audio_capture_get_bus_levels(const gsr_audio_capture *self, float *mic_l, float *mic_r, float *system_l, float *system_r, float *app_l, float *app_r) {
    float ml = 0.0f, mr = 0.0f, sl = 0.0f, sr = 0.0f, al = 0.0f, ar = 0.0f;
    if(self) {
        ml = atomic_load(&self->mic_level_l);
        mr = atomic_load(&self->mic_level_r);
        sl = atomic_load(&self->system_level_l);
        sr = atomic_load(&self->system_level_r);
        al = atomic_load(&self->app_level_l);
        ar = atomic_load(&self->app_level_r);
    }
    if(ml < 0.0f) ml = 0.0f; else if(ml > 1.0f) ml = 1.0f;
    if(mr < 0.0f) mr = 0.0f; else if(mr > 1.0f) mr = 1.0f;
    if(sl < 0.0f) sl = 0.0f; else if(sl > 1.0f) sl = 1.0f;
    if(sr < 0.0f) sr = 0.0f; else if(sr > 1.0f) sr = 1.0f;
    if(al < 0.0f) al = 0.0f; else if(al > 1.0f) al = 1.0f;
    if(ar < 0.0f) ar = 0.0f; else if(ar > 1.0f) ar = 1.0f;
    if(mic_l) *mic_l = ml;
    if(mic_r) *mic_r = mr;
    if(system_l) *system_l = sl;
    if(system_r) *system_r = sr;
    if(app_l) *app_l = al;
    if(app_r) *app_r = ar;
}

int gsr_audio_capture_start(gsr_audio_capture *self, int audio_max_frame_size, bool uses_amix) {
    const size_t audio_buffer_size = audio_max_frame_size * 4 * 2; /* max 4 bytes/sample, 2 channels */
    self->empty_audio = calloc(1, audio_buffer_size);
    if(!self->empty_audio) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "failed to create empty audio");
        return GSR_ERROR_GENERIC;
    }

    for(size_t i = 0; i < self->num_tracks; ++i) {
        gsr_audio_track *track = &self->tracks[i];
        for(size_t j = 0; j < track->num_audio_devices; ++j) {
            gsr_audio_device_capture *device = &track->audio_devices[j];
            device->thread_userdata.audio_capture = self;
            device->thread_userdata.track = track;
            device->thread_userdata.device = device;
            if(!platform_thread_create(&device->thread, audio_device_thread, &device->thread_userdata)) {
                gsr_log(GSR_LOG_LEVEL_ERROR, "failed to create audio thread");
                return GSR_ERROR_GENERIC;
            }
            device->thread_created = true;
        }
    }

    if(uses_amix) {
        if(!platform_thread_create(&self->amix_thread, amix_thread, self)) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "failed to create audio mix thread");
            return GSR_ERROR_GENERIC;
        }
        self->amix_thread_created = true;
    }

    return GSR_ERROR_OK;
}

void gsr_audio_capture_join_threads(gsr_audio_capture *self) {
    for(size_t i = 0; i < self->num_tracks; ++i) {
        gsr_audio_track *track = &self->tracks[i];
        for(size_t j = 0; j < track->num_audio_devices; ++j) {
            gsr_audio_device_capture *device = &track->audio_devices[j];
            if(device->thread_created) {
                platform_thread_join(device->thread, NULL);
                device->thread_created = false;
            }
        }
    }

    if(self->amix_thread_created) {
        platform_thread_join(self->amix_thread, NULL);
        self->amix_thread_created = false;
    }
}

void gsr_audio_capture_flush(gsr_audio_capture *self) {
    AVFrame *aframe = av_frame_alloc();

    platform_mutex_lock(&self->filter_mutex);
    for(size_t i = 0; i < self->num_tracks; ++i) {
        gsr_audio_track *track = &self->tracks[i];
        if(!track->codec_context)
            continue;

        if(track->sink && aframe) {
            for(size_t j = 0; j < track->num_audio_devices; ++j) {
                AVFilterContext *src_filter_ctx = track->audio_devices[j].src_filter_ctx;
                if(src_filter_ctx && av_buffersrc_add_frame(src_filter_ctx, NULL) < 0)
                    gsr_log(GSR_LOG_LEVEL_ERROR, "failed to flush audio filter");
            }
            audio_track_encode_filtered_frames(self, track, aframe);
        }

        if(avcodec_send_frame(track->codec_context, NULL) >= 0)
            gsr_encoder_receive_packets(self->encoder, track->codec_context, track->pts, track->stream_index);
    }
    platform_mutex_unlock(&self->filter_mutex);

    av_frame_free(&aframe);
}

void gsr_audio_capture_lock_filter(gsr_audio_capture *self) {
    platform_mutex_lock(&self->filter_mutex);
}

void gsr_audio_capture_unlock_filter(gsr_audio_capture *self) {
    platform_mutex_unlock(&self->filter_mutex);
}

static int audio_track_alloc_devices(gsr_audio_track *self, size_t num_devices) {
    self->audio_devices = calloc(num_devices, sizeof(gsr_audio_device_capture));
    if(!self->audio_devices) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "failed to allocate audio devices");
        return GSR_ERROR_GENERIC;
    }
    return GSR_ERROR_OK;
}

int gsr_audio_track_init_device_inputs(gsr_audio_track *self, const gsr_merged_audio_inputs *merged_audio_inputs, AVCodecContext *audio_codec_context, int num_channels, double num_audio_frames_shift, AVFilterContext **src_filter_ctx, bool use_amix, int mic_volume_percent, int system_volume_percent, int app_volume_percent, bool audio_limiter_enabled, bool mic_noise_suppression) {
    const int alloc_result = audio_track_alloc_devices(self, merged_audio_inputs->num_items);
    if(alloc_result != GSR_ERROR_OK)
        return alloc_result;

    for(size_t i = 0; i < merged_audio_inputs->num_items; ++i) {
        const gsr_audio_input *audio_input = &merged_audio_inputs->items[i];
        gsr_audio_device_capture *device = &self->audio_devices[i];
        device->audio_input = *audio_input;
        device->src_filter_ctx = use_amix ? src_filter_ctx[i] : NULL;
        /* SourisGSR: effective gain resolved here (per-input vol= or global). */
        const bool is_app = audio_input->type == GSR_AUDIO_INPUT_TYPE_APPLICATION;
        const bool is_mic = souris_device_name_is_mic(audio_input->name);
        atomic_store(&device->volume_gain, souris_resolve_gain(audio_input->has_custom_volume, audio_input->volume,
                                                  is_app, is_mic,
                                                  mic_volume_percent, system_volume_percent, app_volume_percent));

        souris_limiter_init(&device->limiter, audio_codec_context->sample_rate);
        souris_denoise_init(&device->denoise, audio_codec_context->sample_rate);
        device->limiter_enabled = audio_limiter_enabled;
        device->denoise_enabled = mic_noise_suppression && is_mic;

        if(audio_input->name[0] == '\0') {
            device->sound_device.handle = NULL;
            device->sound_device.frames = 0;
        } else {
            char description[GSR_AUDIO_INPUT_NAME_MAX_SIZE + 8];
            snprintf(description, sizeof(description), "gsr-%s", audio_input->name);
            if(sound_device_get_by_name(&device->sound_device, description, audio_input->name, description, num_channels, audio_codec_context->frame_size, audio_codec_context_get_audio_format(audio_codec_context)) != 0) {
                gsr_log(GSR_LOG_LEVEL_ERROR, "failed to get \"%s\" audio device", audio_input->name);
                return GSR_ERROR_GENERIC;
            }
        }

        device->frame = create_audio_frame(audio_codec_context);
        if(!device->frame)
            return GSR_ERROR_GENERIC;
        device->frame->pts = -audio_codec_context->frame_size * num_audio_frames_shift;

        ++self->num_audio_devices;
    }

    return GSR_ERROR_OK;
}

#ifdef GSR_APP_AUDIO
#ifdef _WIN32
/* Windows has no PipeWire combined sink: each app/device input is captured
   directly with WASAPI (process loopback for app:, loopback/capture for
   device ids) and its frames are encoded by the normal per-device thread. */
static int souris_audio_track_init_application_input_win32(gsr_audio_track *self, const gsr_merged_audio_inputs *merged_audio_inputs, AVCodecContext *audio_codec_context, int num_channels, double num_audio_frames_shift, int mic_volume_percent, int system_volume_percent, int app_volume_percent, bool audio_limiter_enabled, bool mic_noise_suppression) {
    const int alloc_result = audio_track_alloc_devices(self, merged_audio_inputs->num_items);
    if(alloc_result != GSR_ERROR_OK)
        return alloc_result;

    for(size_t i = 0; i < merged_audio_inputs->num_items; ++i) {
        const gsr_audio_input *audio_input = &merged_audio_inputs->items[i];
        gsr_audio_device_capture *device = &self->audio_devices[i];
        device->audio_input = *audio_input;
        device->src_filter_ctx = NULL;

        const bool is_app = audio_input->type == GSR_AUDIO_INPUT_TYPE_APPLICATION;
        const bool is_mic = souris_device_name_is_mic(audio_input->name);
        atomic_store(&device->volume_gain, souris_resolve_gain(audio_input->has_custom_volume, audio_input->volume,
                                                  is_app, is_mic,
                                                  mic_volume_percent, system_volume_percent, app_volume_percent));

        souris_limiter_init(&device->limiter, audio_codec_context->sample_rate);
        souris_denoise_init(&device->denoise, audio_codec_context->sample_rate);
        device->limiter_enabled = audio_limiter_enabled;
        device->denoise_enabled = mic_noise_suppression && is_mic;

        /* Re-add the app:/app-inverse: prefix stripped by the -a parser so
           sound_device_get_by_name() can resolve it to a process loopback. */
        char device_name[GSR_AUDIO_INPUT_NAME_MAX_SIZE + 16];
        if(is_app) {
            if(audio_input->inverted)
                snprintf(device_name, sizeof(device_name), "app-inverse:%s", audio_input->name);
            else
                snprintf(device_name, sizeof(device_name), "app:%s", audio_input->name);
        } else {
            snprintf(device_name, sizeof(device_name), "%s", audio_input->name);
        }

        if(device_name[0] == '\0') {
            device->sound_device.handle = NULL;
            device->sound_device.frames = 0;
        } else {
            char description[sizeof(device_name) + 8];
            snprintf(description, sizeof(description), "gsr-%s", device_name);
            if(sound_device_get_by_name(&device->sound_device, device_name, device_name, description, num_channels, audio_codec_context->frame_size, audio_codec_context_get_audio_format(audio_codec_context)) != 0) {
                gsr_log(GSR_LOG_LEVEL_ERROR, "failed to get \"%s\" audio device", device_name);
                return GSR_ERROR_GENERIC;
            }
        }

        device->frame = create_audio_frame(audio_codec_context);
        if(!device->frame)
            return GSR_ERROR_GENERIC;
        device->frame->pts = -audio_codec_context->frame_size * num_audio_frames_shift;

        ++self->num_audio_devices;
    }

    return GSR_ERROR_OK;
}
#endif

int gsr_audio_track_init_application_input(gsr_audio_track *self, const gsr_merged_audio_inputs *merged_audio_inputs, AVCodecContext *audio_codec_context, int num_channels, double num_audio_frames_shift, gsr_pipewire_audio *pipewire_audio, int mic_volume_percent, int system_volume_percent, int app_volume_percent, bool audio_limiter_enabled, bool mic_noise_suppression) {
#ifdef _WIN32
    (void)pipewire_audio;
    return souris_audio_track_init_application_input_win32(self, merged_audio_inputs, audio_codec_context, num_channels, num_audio_frames_shift, mic_volume_percent, system_volume_percent, app_volume_percent, audio_limiter_enabled, mic_noise_suppression);
#else
    (void)mic_noise_suppression;
    const int alloc_result = audio_track_alloc_devices(self, 1);
    if(alloc_result != GSR_ERROR_OK)
        return alloc_result;

    gsr_audio_device_capture *device = &self->audio_devices[0];
    souris_limiter_init(&device->limiter, audio_codec_context->sample_rate);
    souris_denoise_init(&device->denoise, audio_codec_context->sample_rate);
    device->limiter_enabled = audio_limiter_enabled;
    device->denoise_enabled = false;
    /* Combined sink mixes upstream in PipeWire: honor per-input vol= when it is
       unambiguous (single custom or all app customs equal), else global. */
    bool has_app_custom = false;
    float app_custom_vol = 1.0f;
    bool app_custom_mixed = false;
    bool has_device_custom = false;
    for(size_t i = 0; i < merged_audio_inputs->num_items; ++i) {
        const gsr_audio_input *ai = &merged_audio_inputs->items[i];
        if(!ai->has_custom_volume)
            continue;
        if(ai->type == GSR_AUDIO_INPUT_TYPE_APPLICATION) {
            if(!has_app_custom) {
                has_app_custom = true;
                app_custom_vol = ai->volume;
            } else if(fabsf(app_custom_vol - ai->volume) > 1e-6f) {
                app_custom_mixed = true;
            }
        } else {
            has_device_custom = true;
        }
    }
    float gain;
    if(has_app_custom && !app_custom_mixed) {
        gain = app_custom_vol < 0.0f ? 0.0f : (app_custom_vol > 1.0f ? 1.0f : app_custom_vol);
        device->audio_input.type = GSR_AUDIO_INPUT_TYPE_APPLICATION;
        device->audio_input.has_custom_volume = true;
        device->audio_input.volume = gain;
        snprintf(device->audio_input.name, sizeof(device->audio_input.name), "combined-app");
    } else {
        if(app_custom_mixed)
            gsr_log(GSR_LOG_LEVEL_WARNING, "multiple app vol= values in one -a track mixed into a single combined sink, using global -app-volume %d instead", app_volume_percent);
        if(has_device_custom)
            gsr_log(GSR_LOG_LEVEL_WARNING, "device vol= inside an app-audio track shares the combined sink gain, using global volumes instead");
        device->audio_input.type = GSR_AUDIO_INPUT_TYPE_APPLICATION;
        device->audio_input.has_custom_volume = false;
        device->audio_input.volume = 1.0f;
        snprintf(device->audio_input.name, sizeof(device->audio_input.name), "combined-app");
        gain = souris_volume_percent_to_gain(app_volume_percent);
        (void)mic_volume_percent;
        (void)system_volume_percent;
    }
    atomic_store(&device->volume_gain, gain);
    device->frame = create_audio_frame(audio_codec_context);
    if(!device->frame)
        return GSR_ERROR_GENERIC;
    device->frame->pts = -audio_codec_context->frame_size * num_audio_frames_shift;
    ++self->num_audio_devices;

    char random_str[8];
    if(!generate_random_characters_standard_alphabet(random_str, sizeof(random_str))) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "failed to generate random string");
        return GSR_ERROR_GENERIC;
    }

    char combined_sink_name[64];
    snprintf(combined_sink_name, sizeof(combined_sink_name), "gsr-combined-%.*s.monitor", (int)sizeof(random_str), random_str);

    if(sound_device_get_by_name(&device->sound_device, combined_sink_name, "", "sourisgsr", num_channels, audio_codec_context->frame_size, audio_codec_context_get_audio_format(audio_codec_context)) != 0) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "failed to setup audio recording to combined sink");
        return GSR_ERROR_GENERIC;
    }

    const char **audio_devices_sources = calloc(merged_audio_inputs->num_items, sizeof(const char*));
    const char **app_names = calloc(merged_audio_inputs->num_items, sizeof(const char*));
    if(!audio_devices_sources || !app_names) {
        free(audio_devices_sources);
        free(app_names);
        gsr_log(GSR_LOG_LEVEL_ERROR, "failed to allocate application audio names");
        return GSR_ERROR_GENERIC;
    }

    size_t num_audio_devices_sources = 0;
    size_t num_app_names = 0;
    bool app_audio_inverted = false;
    for(size_t i = 0; i < merged_audio_inputs->num_items; ++i) {
        const gsr_audio_input *audio_input = &merged_audio_inputs->items[i];
        if(audio_input->type == GSR_AUDIO_INPUT_TYPE_DEVICE) {
            audio_devices_sources[num_audio_devices_sources] = audio_input->name;
            ++num_audio_devices_sources;
        } else if(audio_input->type == GSR_AUDIO_INPUT_TYPE_APPLICATION) {
            app_names[num_app_names] = audio_input->name;
            ++num_app_names;
            app_audio_inverted = audio_input->inverted;
        }
    }

    int result = GSR_ERROR_OK;
    if(num_audio_devices_sources > 0) {
        if(!gsr_pipewire_audio_add_link_from_sources_to_stream(pipewire_audio, audio_devices_sources, num_audio_devices_sources, combined_sink_name)) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "failed to add application audio link");
            result = GSR_ERROR_GENERIC;
        }
    }

    if(result == GSR_ERROR_OK) {
        const bool link_added = app_audio_inverted
            ? gsr_pipewire_audio_add_link_from_apps_to_stream_inverted(pipewire_audio, app_names, num_app_names, combined_sink_name)
            : gsr_pipewire_audio_add_link_from_apps_to_stream(pipewire_audio, app_names, num_app_names, combined_sink_name);
        if(!link_added) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "failed to add application audio link");
            result = GSR_ERROR_GENERIC;
        }
    }

    free(audio_devices_sources);
    free(app_names);
    return result;
#endif /* _WIN32 */
}
#endif

void gsr_audio_track_deinit(gsr_audio_track *self) {
    for(size_t i = 0; i < self->num_audio_devices; ++i) {
        gsr_audio_device_capture *device = &self->audio_devices[i];
        sound_device_close(&device->sound_device);
        if(device->frame)
            av_frame_free(&device->frame);
    }

    if(self->audio_devices) {
        free(self->audio_devices);
        self->audio_devices = NULL;
    }
    self->num_audio_devices = 0;

    if(self->graph)
        avfilter_graph_free(&self->graph);

    if(self->codec_context)
        avcodec_free_context(&self->codec_context);
}
