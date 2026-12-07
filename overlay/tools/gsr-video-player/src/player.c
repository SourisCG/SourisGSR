#ifdef _WIN32

#define _CRT_SECURE_NO_WARNINGS
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0602
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <mmreg.h>
#include <mmdeviceapi.h>
#include <audioclient.h>

#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "mmdevapi.lib")

#include "player.h"
#include "utils.h"
#include "hw_decoder.h"
#include "volume.h"

#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libavutil/pixfmt.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VIDEO_FRAME_QUEUE_SIZE 16

typedef struct {
    int stream_index;
    AVCodecContext *decoder;
    struct SwrContext *swr;
    AVAudioFifo *fifo;
    bool enabled;
    bool failed;
    float volume;
} win_audio_track;

struct player {
    AVFormatContext *format_ctx;
    AVStream *video_stream;
    int video_stream_index;
    int64_t duration_us;
    int64_t start_time_us;

    AVCodecContext *video_codec_ctx;
    AVBufferRef *hw_device_ctx;
    bool hardware_decoding;
    struct SwsContext *sws;
    AVFrame *decoded_frame;
    AVFrame *sw_frame;
    AVFrame *rgba_frame;
    AVPacket *packet;

    AVFrame **frame_queue;
    int frame_queue_head;
    int frame_queue_count;

    bool eof;
    bool video_drained;

    bool clock_started;
    int64_t clock_anchor_position_us;
    uint64_t clock_anchor_time_us;

    bool seek_requested;
    int64_t pending_seek_us;
    int64_t current_start_position_us;

    bool paused;
    bool paused_needs_frame;
    int64_t paused_position_us;
    int pending_steps;

    bool muted;
    float volume;

    player_range *ranges;
    int num_ranges;

    win_audio_track *audio_tracks;
    int num_audio_tracks;
    AVFrame *audio_frame;

    IAudioClient *audio_client;
    IAudioRenderClient *audio_render;
    WAVEFORMATEX *mix_format;
    UINT32 audio_buffer_frames;
    int mix_rate;
    int mix_channels;
    bool mix_is_float;
    int64_t audio_anchor_position_us;
    uint64_t audio_anchor_time_us;
    uint64_t audio_frames_written;
    bool audio_drained;
    bool com_initialized;
    float *mix_buffer;
    float *track_buffer;
};

static int64_t frame_pts_us(const player *self, const AVFrame *frame) {
    int64_t timestamp = frame->best_effort_timestamp != AV_NOPTS_VALUE ? frame->best_effort_timestamp : frame->pts;
    if (timestamp == AV_NOPTS_VALUE)
        return AV_NOPTS_VALUE;
    return av_rescale_q(timestamp, self->video_stream->time_base, AV_TIME_BASE_Q) - self->start_time_us;
}

static int64_t frame_duration_us(const player *self) {
    AVRational frame_rate = self->video_stream->avg_frame_rate;
    if (frame_rate.num <= 0 || frame_rate.den <= 0)
        frame_rate = self->video_stream->r_frame_rate;
    if (frame_rate.num <= 0 || frame_rate.den <= 0)
        return 33333;
    return av_rescale_q(1, av_inv_q(frame_rate), AV_TIME_BASE_Q);
}

static void clear_frame_queue(player *self) {
    while (self->frame_queue_count > 0) {
        AVFrame *frame = self->frame_queue[self->frame_queue_head];
        av_frame_free(&frame);
        self->frame_queue_head = (self->frame_queue_head + 1) % VIDEO_FRAME_QUEUE_SIZE;
        --self->frame_queue_count;
    }
    self->frame_queue_head = 0;
}

static AVFrame *frame_queue_peek(player *self) {
    return self->frame_queue_count > 0 ? self->frame_queue[self->frame_queue_head] : NULL;
}

static void frame_queue_pop_free(player *self) {
    if (self->frame_queue_count == 0)
        return;
    AVFrame *frame = self->frame_queue[self->frame_queue_head];
    av_frame_free(&frame);
    self->frame_queue_head = (self->frame_queue_head + 1) % VIDEO_FRAME_QUEUE_SIZE;
    --self->frame_queue_count;
}

static enum AVPixelFormat select_hw_pixel_format(AVCodecContext *codec_ctx, const enum AVPixelFormat *formats) {
    const enum AVPixelFormat wanted = (enum AVPixelFormat)(intptr_t)codec_ctx->opaque;
    for (const enum AVPixelFormat *format = formats; *format != AV_PIX_FMT_NONE; ++format) {
        if (*format == wanted)
            return *format;
    }
    return avcodec_default_get_format(codec_ctx, formats);
}

static bool open_video_decoder(player *self, const char **error) {
    const enum AVCodecID codec_id = self->video_stream->codecpar->codec_id;
    const AVCodec *codec = NULL;

    if (av_hwdevice_ctx_create(&self->hw_device_ctx, AV_HWDEVICE_TYPE_D3D11VA, NULL, NULL, 0) >= 0) {
        const AVCodec *hw_codec = find_hw_decoder(codec_id, AV_HWDEVICE_TYPE_D3D11VA, AV_PIX_FMT_D3D11);
        if (hw_codec) {
            codec = hw_codec;
            self->hardware_decoding = true;
        }
    }

    if (!codec) {
        av_buffer_unref(&self->hw_device_ctx);
        codec = avcodec_find_decoder(codec_id);
        self->hardware_decoding = false;
    }
    if (!codec) {
        *error = "no decoder for the video codec";
        return false;
    }

    self->video_codec_ctx = avcodec_alloc_context3(codec);
    if (!self->video_codec_ctx || avcodec_parameters_to_context(self->video_codec_ctx, self->video_stream->codecpar) < 0) {
        *error = "failed to allocate the video decoder";
        return false;
    }

    self->video_codec_ctx->pkt_timebase = self->video_stream->time_base;
    if (self->hardware_decoding) {
        self->video_codec_ctx->hw_device_ctx = av_buffer_ref(self->hw_device_ctx);
        self->video_codec_ctx->opaque = (void*)(intptr_t)AV_PIX_FMT_D3D11;
        self->video_codec_ctx->get_format = select_hw_pixel_format;
    } else {
        self->video_codec_ctx->thread_count = 0;
    }

    if (avcodec_open2(self->video_codec_ctx, codec, NULL) < 0) {
        if (self->hardware_decoding) {
            /* Retry with software decoding. */
            avcodec_free_context(&self->video_codec_ctx);
            av_buffer_unref(&self->hw_device_ctx);
            self->hardware_decoding = false;
            codec = avcodec_find_decoder(codec_id);
            self->video_codec_ctx = codec ? avcodec_alloc_context3(codec) : NULL;
            if (!self->video_codec_ctx || avcodec_parameters_to_context(self->video_codec_ctx, self->video_stream->codecpar) < 0
                || avcodec_open2(self->video_codec_ctx, codec, NULL) < 0) {
                *error = "failed to open the video decoder";
                return false;
            }
            self->video_codec_ctx->pkt_timebase = self->video_stream->time_base;
            self->video_codec_ctx->thread_count = 0;
        } else {
            *error = "failed to open the video decoder";
            return false;
        }
    }
    return true;
}

static void receive_video_frames(player *self) {
    for (;;) {
        if (self->frame_queue_count >= VIDEO_FRAME_QUEUE_SIZE)
            return;

        const int result = avcodec_receive_frame(self->video_codec_ctx, self->decoded_frame);
        if (result < 0)
            return;

        AVFrame *stored = av_frame_alloc();
        if (!stored) {
            av_frame_unref(self->decoded_frame);
            return;
        }

        if (self->decoded_frame->hw_frames_ctx) {
            av_frame_unref(self->sw_frame);
            if (av_hwframe_transfer_data(self->sw_frame, self->decoded_frame, 0) < 0) {
                av_frame_free(&stored);
                av_frame_unref(self->decoded_frame);
                continue;
            }
            av_frame_copy_props(self->sw_frame, self->decoded_frame);
            self->sw_frame->pts = self->decoded_frame->pts;
            self->sw_frame->best_effort_timestamp = self->decoded_frame->best_effort_timestamp;
            av_frame_move_ref(stored, self->sw_frame);
        } else {
            av_frame_move_ref(stored, self->decoded_frame);
        }

        const int tail = (self->frame_queue_head + self->frame_queue_count) % VIDEO_FRAME_QUEUE_SIZE;
        self->frame_queue[tail] = stored;
        ++self->frame_queue_count;
    }
}

static void present_frame(player *self, AVFrame *frame, const render_target *target) {
    if (!target || !target->header)
        return;

    av_frame_unref(self->rgba_frame);
    self->rgba_frame->format = AV_PIX_FMT_RGBA;
    self->rgba_frame->width = target->width;
    self->rgba_frame->height = target->height;
    if (av_frame_get_buffer(self->rgba_frame, 0) < 0)
        return;

    self->sws = sws_getCachedContext(self->sws, frame->width, frame->height, frame->format,
                                     target->width, target->height, AV_PIX_FMT_RGBA,
                                     SWS_BILINEAR, NULL, NULL, NULL);
    if (!self->sws)
        return;

    if (sws_scale(self->sws, (const uint8_t *const *)frame->data, frame->linesize, 0, frame->height,
                  self->rgba_frame->data, self->rgba_frame->linesize) <= 0)
        return;

    SourisSharedVideoHeader *header = target->header;
    uint8_t *destination = (uint8_t*)(header + 1);
    const size_t row_size = (size_t)target->width * 4;
    header->lock = 1;
    header->width = (uint32_t)target->width;
    header->height = (uint32_t)target->height;
    for (int y = 0; y < target->height; ++y) {
        memcpy(destination + (size_t)y * row_size, self->rgba_frame->data[0] + (ptrdiff_t)y * self->rgba_frame->linesize[0], row_size);
    }
    header->frame_seq = header->frame_seq + 1;
    header->lock = 0;
}

static int find_audio_track(const player *self, int stream_index) {
    for (int i = 0; i < self->num_audio_tracks; ++i) {
        if (self->audio_tracks[i].stream_index == stream_index)
            return i;
    }
    return -1;
}

static void audio_enqueue_frame(player *self, win_audio_track *track, const AVFrame *frame) {
    if (!track->swr) {
        AVChannelLayout input_layout = frame->ch_layout;
        if (input_layout.order == AV_CHANNEL_ORDER_UNSPEC && input_layout.nb_channels > 0)
            av_channel_layout_default(&input_layout, input_layout.nb_channels);

        AVChannelLayout output_layout;
        av_channel_layout_default(&output_layout, self->mix_channels);
        const int result = swr_alloc_set_opts2(&track->swr, &output_layout, AV_SAMPLE_FMT_FLT, self->mix_rate,
                                               &input_layout, frame->format, frame->sample_rate, 0, NULL);
        av_channel_layout_uninit(&output_layout);
        if (result < 0 || !track->swr || swr_init(track->swr) < 0) {
            if (track->swr)
                swr_free(&track->swr);
            track->failed = true;
            return;
        }
    }

    const int out_count = swr_get_out_samples(track->swr, frame->nb_samples);
    if (out_count <= 0)
        return;

    uint8_t **converted = NULL;
    int linesize = 0;
    if (av_samples_alloc_array_and_samples(&converted, &linesize, self->mix_channels, out_count, AV_SAMPLE_FMT_FLT, 0) < 0)
        return;

    const int got = swr_convert(track->swr, converted, out_count, (const uint8_t**)frame->extended_data, frame->nb_samples);
    if (got > 0 && track->fifo)
        av_audio_fifo_write(track->fifo, (void**)converted, got);

    if (converted) {
        av_freep(&converted[0]);
        av_freep(&converted);
    }
}

static void audio_decode_packet(player *self, win_audio_track *track, const AVPacket *packet) {
    if (!track->decoder || track->failed)
        return;

    int send_result = avcodec_send_packet(track->decoder, packet);
    if (send_result == AVERROR(EAGAIN)) {
        for (;;) {
            const int result = avcodec_receive_frame(track->decoder, self->audio_frame);
            if (result < 0)
                break;
            audio_enqueue_frame(self, track, self->audio_frame);
            av_frame_unref(self->audio_frame);
        }
        avcodec_send_packet(track->decoder, packet);
    }

    for (;;) {
        const int result = avcodec_receive_frame(track->decoder, self->audio_frame);
        if (result < 0)
            return;
        audio_enqueue_frame(self, track, self->audio_frame);
        av_frame_unref(self->audio_frame);
    }
}

static void audio_reset(player *self, int64_t anchor_us) {
    self->audio_anchor_position_us = anchor_us;
    self->audio_frames_written = 0;
    self->audio_anchor_time_us = monotonic_us();
    self->audio_drained = false;

    for (int i = 0; i < self->num_audio_tracks; ++i) {
        win_audio_track *track = &self->audio_tracks[i];
        if (track->decoder)
            avcodec_flush_buffers(track->decoder);
        if (track->fifo)
            av_audio_fifo_reset(track->fifo);
    }

    if (self->audio_client) {
        self->audio_client->lpVtbl->Stop(self->audio_client);
        self->audio_client->lpVtbl->Reset(self->audio_client);
        if (!self->paused)
            self->audio_client->lpVtbl->Start(self->audio_client);
    }
}

static void player_pump(player *self) {
    for (int i = 0; i < 64 && self->frame_queue_count < 4 && !self->eof; ++i) {
        av_packet_unref(self->packet);
        const int result = av_read_frame(self->format_ctx, self->packet);
        if (result < 0) {
            self->eof = true;
            if (!self->video_drained) {
                self->video_drained = true;
                avcodec_send_packet(self->video_codec_ctx, NULL);
                receive_video_frames(self);
            }
            if (!self->audio_drained) {
                self->audio_drained = true;
                for (int track_index = 0; track_index < self->num_audio_tracks; ++track_index) {
                    win_audio_track *track = &self->audio_tracks[track_index];
                    if (track->decoder)
                        audio_decode_packet(self, track, NULL);
                }
            }
            break;
        }

        if (self->packet->stream_index == self->video_stream_index) {
            const int send_result = avcodec_send_packet(self->video_codec_ctx, self->packet);
            if (send_result == AVERROR(EAGAIN)) {
                receive_video_frames(self);
                avcodec_send_packet(self->video_codec_ctx, self->packet);
            }
            receive_video_frames(self);
        } else {
            const int track_index = find_audio_track(self, self->packet->stream_index);
            if (track_index >= 0) {
                win_audio_track *track = &self->audio_tracks[track_index];
                const bool has_room = track->fifo && av_audio_fifo_size(track->fifo) < self->mix_rate * 2;
                if (self->audio_client && track->enabled && !track->failed && has_room)
                    audio_decode_packet(self, track, self->packet);
            }
        }
        av_packet_unref(self->packet);
    }

    if (self->eof)
        receive_video_frames(self);
}

static void audio_write_frames(player *self, UINT32 frames) {
    const size_t sample_count = (size_t)frames * (size_t)self->mix_channels;
    memset(self->mix_buffer, 0, sample_count * sizeof(float));

    for (int i = 0; i < self->num_audio_tracks; ++i) {
        win_audio_track *track = &self->audio_tracks[i];
        if (!track->enabled || !track->fifo)
            continue;

        const int available = av_audio_fifo_size(track->fifo);
        const int take = available < (int)frames ? available : (int)frames;
        if (take <= 0)
            continue;

        void *buffers[1] = { self->track_buffer };
        const int got = av_audio_fifo_read(track->fifo, buffers, take);
        if (got <= 0)
            continue;

        const float gain = self->muted ? 0.0f : volume_to_gain(track->volume) * volume_to_gain(self->volume);
        const size_t count = (size_t)got * (size_t)self->mix_channels;
        for (size_t sample = 0; sample < count; ++sample)
            self->mix_buffer[sample] += self->track_buffer[sample] * gain;
    }

    BYTE *output = NULL;
    if (FAILED(self->audio_render->lpVtbl->GetBuffer(self->audio_render, frames, &output)) || !output)
        return;

    if (self->mix_is_float) {
        memcpy(output, self->mix_buffer, sample_count * sizeof(float));
    } else {
        int16_t *samples = (int16_t*)output;
        for (size_t sample = 0; sample < sample_count; ++sample) {
            const float value = self->mix_buffer[sample] < -1.0f ? -1.0f : (self->mix_buffer[sample] > 1.0f ? 1.0f : self->mix_buffer[sample]);
            samples[sample] = (int16_t)lrintf(value * 32767.0f);
        }
    }

    self->audio_render->lpVtbl->ReleaseBuffer(self->audio_render, frames, 0);
}

static void audio_update(player *self) {
    if (!self->audio_client || !self->audio_render || self->paused || self->seek_requested || !self->clock_started)
        return;

    const int64_t position_us = self->clock_anchor_position_us + (int64_t)(monotonic_us() - self->clock_anchor_time_us);
    const int64_t elapsed_us = position_us - self->audio_anchor_position_us;
    if (elapsed_us <= 0)
        return;

    const uint64_t desired = (uint64_t)((double)elapsed_us * (double)self->mix_rate / 1e6);
    if (desired <= self->audio_frames_written)
        return;

    UINT32 padding = 0;
    if (FAILED(self->audio_client->lpVtbl->GetCurrentPadding(self->audio_client, &padding)))
        return;

    const UINT32 available = self->audio_buffer_frames > padding ? self->audio_buffer_frames - padding : 0;
    const uint64_t needed = desired - self->audio_frames_written;
    const UINT32 frames = (UINT32)(needed < available ? needed : available);
    if (frames == 0)
        return;

    audio_write_frames(self, frames);
    self->audio_frames_written += frames;
}

static void audio_device_deinit(player *self) {
    if (self->audio_render) {
        self->audio_render->lpVtbl->Release(self->audio_render);
        self->audio_render = NULL;
    }
    if (self->audio_client) {
        self->audio_client->lpVtbl->Stop(self->audio_client);
        self->audio_client->lpVtbl->Release(self->audio_client);
        self->audio_client = NULL;
    }
    if (self->mix_format) {
        CoTaskMemFree(self->mix_format);
        self->mix_format = NULL;
    }
    free(self->mix_buffer);
    self->mix_buffer = NULL;
    free(self->track_buffer);
    self->track_buffer = NULL;
    if (self->com_initialized) {
        CoUninitialize();
        self->com_initialized = false;
    }
}

static const GUID g_clsid_mmdevice_enumerator = {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
static const GUID g_iid_mmdevice_enumerator = {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
static const GUID g_iid_iaudio_client = {0x1CB9AD4C, 0xDBFA, 0x4C32, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}};
static const GUID g_iid_iaudio_render_client = {0xF294ACFC, 0x3146, 0x4483, {0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2}};

static bool audio_device_init(player *self) {
    IMMDeviceEnumerator *enumerator = NULL;
    IMMDevice *device = NULL;
    IAudioClient *client = NULL;
    WAVEFORMATEX *mix_format = NULL;
    IAudioRenderClient *render = NULL;

    HRESULT result = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (SUCCEEDED(result))
        self->com_initialized = true;
    else if (result != RPC_E_CHANGED_MODE)
        return false;

    result = CoCreateInstance(&g_clsid_mmdevice_enumerator, NULL, CLSCTX_ALL, &g_iid_mmdevice_enumerator, (void**)&enumerator);
    if (FAILED(result) || !enumerator)
        goto fail;

    result = enumerator->lpVtbl->GetDefaultAudioEndpoint(enumerator, eRender, eConsole, &device);
    if (FAILED(result) || !device)
        goto fail;

    result = device->lpVtbl->Activate(device, &g_iid_iaudio_client, CLSCTX_ALL, NULL, (void**)&client);
    if (FAILED(result) || !client)
        goto fail;

    result = client->lpVtbl->GetMixFormat(client, &mix_format);
    if (FAILED(result) || !mix_format)
        goto fail;

    result = client->lpVtbl->Initialize(client, AUDCLNT_SHAREMODE_SHARED, 0, 5000000, 0, mix_format, NULL);
    if (FAILED(result))
        goto fail;

    UINT32 buffer_frames = 0;
    result = client->lpVtbl->GetBufferSize(client, &buffer_frames);
    if (FAILED(result) || buffer_frames == 0)
        goto fail;

    result = client->lpVtbl->GetService(client, &g_iid_iaudio_render_client, (void**)&render);
    if (FAILED(result) || !render)
        goto fail;

    self->mix_rate = (int)mix_format->nSamplesPerSec;
    self->mix_channels = (int)mix_format->nChannels;
    self->mix_is_float = mix_format->wBitsPerSample == 32;
    self->audio_buffer_frames = buffer_frames;
    self->mix_buffer = calloc((size_t)buffer_frames * (size_t)self->mix_channels, sizeof(float));
    self->track_buffer = calloc((size_t)buffer_frames * (size_t)self->mix_channels, sizeof(float));
    if (!self->mix_buffer || !self->track_buffer)
        goto fail;

    self->audio_client = client;
    self->audio_render = render;
    self->mix_format = mix_format;
    client->lpVtbl->Start(client);

    enumerator->lpVtbl->Release(enumerator);
    device->lpVtbl->Release(device);
    return true;

fail:
    if (render)
        render->lpVtbl->Release(render);
    if (client)
        client->lpVtbl->Release(client);
    if (mix_format)
        CoTaskMemFree(mix_format);
    if (device)
        device->lpVtbl->Release(device);
    if (enumerator)
        enumerator->lpVtbl->Release(enumerator);
    audio_device_deinit(self);
    return false;
}

static void audio_tracks_init(player *self) {
    int count = 0;
    for (unsigned int i = 0; i < self->format_ctx->nb_streams; ++i) {
        if (self->format_ctx->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO)
            ++count;
    }

    if (count == 0)
        return;

    self->audio_tracks = calloc((size_t)count, sizeof(*self->audio_tracks));
    if (!self->audio_tracks)
        return;
    self->num_audio_tracks = count;

    int index = 0;
    for (unsigned int i = 0; i < self->format_ctx->nb_streams; ++i) {
        AVStream *stream = self->format_ctx->streams[i];
        if (stream->codecpar->codec_type != AVMEDIA_TYPE_AUDIO)
            continue;

        win_audio_track *track = &self->audio_tracks[index++];
        track->stream_index = (int)i;
        track->enabled = true;
        track->volume = 1.0f;
        track->fifo = av_audio_fifo_alloc(AV_SAMPLE_FMT_FLT, self->mix_channels, 1);

        const AVCodec *codec = avcodec_find_decoder(stream->codecpar->codec_id);
        track->decoder = codec ? avcodec_alloc_context3(codec) : NULL;
        if (track->decoder
            && (avcodec_parameters_to_context(track->decoder, stream->codecpar) < 0
                || avcodec_open2(track->decoder, codec, NULL) < 0)) {
            avcodec_free_context(&track->decoder);
        }
        if (!track->decoder)
            track->failed = true;
    }
}

static int64_t clamp_position(const player *self, int64_t position_us) {
    if (position_us < 0)
        position_us = 0;
    if (self->duration_us > 0 && position_us > self->duration_us)
        position_us = self->duration_us;
    return position_us;
}

static void request_seek(player *self, int64_t position_us) {
    self->pending_seek_us = clamp_position(self, position_us);
    self->seek_requested = true;
    self->paused_position_us = self->pending_seek_us;
    self->paused_needs_frame = true;
}

static void perform_seek(player *self) {
    const int64_t target_us = clamp_position(self, self->pending_seek_us);
    const int64_t timestamp = av_rescale_q(target_us + self->start_time_us, AV_TIME_BASE_Q, self->video_stream->time_base);
    av_seek_frame(self->format_ctx, self->video_stream_index, timestamp, AVSEEK_FLAG_BACKWARD);

    if (self->video_codec_ctx)
        avcodec_flush_buffers(self->video_codec_ctx);
    clear_frame_queue(self);

    self->eof = false;
    self->video_drained = false;
    self->audio_drained = false;
    self->current_start_position_us = target_us;
    self->clock_started = false;
    self->clock_anchor_position_us = target_us;
    self->clock_anchor_time_us = monotonic_us();
    self->paused_position_us = target_us;
    self->paused_needs_frame = true;
    self->seek_requested = false;
    audio_reset(self, target_us);
}

static bool position_in_play_ranges(const player *self, int64_t position_us) {
    if (self->num_ranges == 0)
        return true;
    for (int i = 0; i < self->num_ranges; ++i) {
        if (position_us + 1000 >= self->ranges[i].start_seconds * 1e6
            && position_us < self->ranges[i].end_seconds * 1e6)
            return true;
    }
    return false;
}

static int64_t next_play_range_start(const player *self, int64_t position_us) {
    if (self->num_ranges == 0)
        return -1;
    for (int i = 0; i < self->num_ranges; ++i) {
        const int64_t start_us = (int64_t)(self->ranges[i].start_seconds * 1e6);
        if (start_us > position_us)
            return start_us;
    }
    return (int64_t)(self->ranges[0].start_seconds * 1e6);
}

static void update_paused(player *self, const render_target *target) {
    if (self->pending_steps > 0) {
        while (self->pending_steps > 0) {
            if (self->frame_queue_count == 0) {
                player_pump(self);
                if (self->frame_queue_count == 0)
                    break;
            }

            AVFrame *frame = frame_queue_peek(self);
            const int64_t pts = frame_pts_us(self, frame);
            present_frame(self, frame, target);
            frame_queue_pop_free(self);
            if (pts != AV_NOPTS_VALUE)
                self->paused_position_us = pts;
            self->current_start_position_us = self->paused_position_us;
            self->paused_needs_frame = false;
            --self->pending_steps;
        }
        return;
    }

    if (!self->paused_needs_frame)
        return;

    if (self->frame_queue_count == 0)
        player_pump(self);

    while (self->frame_queue_count > 0) {
        AVFrame *frame = frame_queue_peek(self);
        const int64_t pts = frame_pts_us(self, frame);
        if (pts != AV_NOPTS_VALUE && pts + 40000 < self->paused_position_us) {
            frame_queue_pop_free(self);
            continue;
        }
        break;
    }

    if (self->frame_queue_count > 0) {
        AVFrame *frame = frame_queue_peek(self);
        const int64_t pts = frame_pts_us(self, frame);
        present_frame(self, frame, target);
        frame_queue_pop_free(self);
        if (pts != AV_NOPTS_VALUE)
            self->paused_position_us = pts;
        self->paused_needs_frame = false;
    }
}

void player_update(player *self, const render_target *target, uint64_t *next_update_in_us) {
    if (!self || !next_update_in_us)
        return;

    *next_update_in_us = 2000;

    if (self->seek_requested)
        perform_seek(self);

    if (!self->paused)
        player_pump(self);

    if (self->paused) {
        update_paused(self, target);
        *next_update_in_us = 10000;
        return;
    }

    if (!self->clock_started) {
        self->clock_anchor_position_us = self->current_start_position_us;
        self->clock_anchor_time_us = monotonic_us();
        self->clock_started = true;
    }

    const int64_t position_us = self->clock_anchor_position_us + (int64_t)(monotonic_us() - self->clock_anchor_time_us);

    while (self->frame_queue_count > 0) {
        AVFrame *frame = frame_queue_peek(self);
        const int64_t pts = frame_pts_us(self, frame);
        if (pts != AV_NOPTS_VALUE && pts + 50000 < position_us) {
            frame_queue_pop_free(self);
            continue;
        }
        if (pts == AV_NOPTS_VALUE || pts <= position_us + 5000) {
            present_frame(self, frame, target);
            frame_queue_pop_free(self);
            continue;
        }
        break;
    }

    if (self->num_ranges > 0 && !position_in_play_ranges(self, position_us)) {
        const int64_t next_start = next_play_range_start(self, position_us);
        if (next_start >= 0)
            request_seek(self, next_start);
    }

    if (!self->seek_requested && self->eof && self->frame_queue_count == 0) {
        const int64_t loop_start = self->num_ranges > 0 ? (int64_t)(self->ranges[0].start_seconds * 1e6) : 0;
        if (self->duration_us <= 0 || position_us >= self->duration_us - 50000)
            request_seek(self, loop_start);
    }

    audio_update(self);

    if (self->frame_queue_count > 0) {
        const int64_t pts = frame_pts_us(self, frame_queue_peek(self));
        if (pts != AV_NOPTS_VALUE && pts > position_us) {
            const int64_t delay = pts - position_us;
            *next_update_in_us = delay > 10000 ? 10000 : (delay > 1000 ? (uint64_t)delay : 1000);
        } else {
            *next_update_in_us = 1000;
        }
    }
}

player *player_create(const char *filepath, const gpu_device *gpu, egl_context *egl, const char **error) {
    (void)gpu;
    (void)egl;
    *error = NULL;

    player *self = calloc(1, sizeof(*self));
    if (!self) {
        *error = "out of memory";
        return NULL;
    }

    self->packet = av_packet_alloc();
    self->decoded_frame = av_frame_alloc();
    self->sw_frame = av_frame_alloc();
    self->rgba_frame = av_frame_alloc();
    self->audio_frame = av_frame_alloc();
    self->frame_queue = calloc(VIDEO_FRAME_QUEUE_SIZE, sizeof(AVFrame*));
    if (!self->packet || !self->decoded_frame || !self->sw_frame || !self->rgba_frame
        || !self->audio_frame || !self->frame_queue) {
        *error = "out of memory";
        goto fail;
    }

    if (avformat_open_input(&self->format_ctx, filepath, NULL, NULL) < 0) {
        *error = "failed to open file";
        goto fail;
    }
    if (avformat_find_stream_info(self->format_ctx, NULL) < 0) {
        *error = "failed to find stream info";
        goto fail;
    }

    self->video_stream_index = av_find_best_stream(self->format_ctx, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    if (self->video_stream_index < 0) {
        *error = "file has no video stream";
        goto fail;
    }
    self->video_stream = self->format_ctx->streams[self->video_stream_index];
    self->duration_us = self->format_ctx->duration > 0 ? self->format_ctx->duration : 0;
    self->start_time_us = self->format_ctx->start_time != AV_NOPTS_VALUE ? self->format_ctx->start_time : 0;

    if (!open_video_decoder(self, error))
        goto fail;

    self->volume = 1.0f;
    self->mix_rate = 48000;
    self->mix_channels = 2;
    self->paused_position_us = 0;
    self->clock_anchor_position_us = 0;
    self->clock_anchor_time_us = monotonic_us();

    if (!audio_device_init(self))
        fprintf(stderr, "[player] audio output is unavailable, continuing without audio\n");
    audio_tracks_init(self);

    return self;

fail:
    player_destroy(self);
    return NULL;
}

void player_destroy(player *self) {
    if (!self)
        return;

    clear_frame_queue(self);
    free(self->frame_queue);

    audio_device_deinit(self);
    for (int i = 0; i < self->num_audio_tracks; ++i) {
        win_audio_track *track = &self->audio_tracks[i];
        if (track->decoder)
            avcodec_free_context(&track->decoder);
        if (track->swr)
            swr_free(&track->swr);
        if (track->fifo)
            av_audio_fifo_free(track->fifo);
    }
    free(self->audio_tracks);

    av_frame_free(&self->audio_frame);
    av_frame_free(&self->rgba_frame);
    av_frame_free(&self->sw_frame);
    av_frame_free(&self->decoded_frame);
    av_packet_free(&self->packet);

    sws_freeContext(self->sws);
    avcodec_free_context(&self->video_codec_ctx);
    av_buffer_unref(&self->hw_device_ctx);
    avformat_close_input(&self->format_ctx);
    free(self->ranges);
    free(self);
}

void player_get_video_size(const player *self, int *width, int *height) {
    *width = self->video_stream->codecpar->width;
    *height = self->video_stream->codecpar->height;
}

double player_get_duration_seconds(const player *self) {
    return (double)self->duration_us / 1e6;
}

double player_get_position_seconds(player *self) {
    if (self->seek_requested)
        return (double)self->pending_seek_us / 1e6;
    if (self->paused)
        return (double)self->paused_position_us / 1e6;
    if (!self->clock_started)
        return (double)self->current_start_position_us / 1e6;

    const double position_seconds = (double)(self->clock_anchor_position_us + (int64_t)(monotonic_us() - self->clock_anchor_time_us)) / 1e6;
    if (position_seconds < 0.0)
        return 0.0;
    return self->duration_us > 0 ? fmin(position_seconds, player_get_duration_seconds(self)) : position_seconds;
}

bool player_seek_to_seconds(player *self, double seconds, player_seek_mode mode) {
    (void)mode;
    if (self->duration_us <= 0)
        return false;

    request_seek(self, (int64_t)llround(clamp_double(seconds, 0.0, player_get_duration_seconds(self)) * 1e6));
    return true;
}

void player_seek_relative(player *self, double seconds) {
    if (self->duration_us <= 0)
        return;
    const int64_t position_us = (int64_t)llround(player_get_position_seconds(self) * 1e6);
    request_seek(self, position_us + (int64_t)llround(seconds * 1e6));
}

void player_seek_relative_keyframe(player *self, double seconds) {
    player_seek_relative(self, seconds);
}

void player_step_frames(player *self, int num_frames) {
    if (num_frames == 0)
        return;

    if (!self->paused)
        player_set_paused(self, true);

    if (num_frames > 0) {
        self->pending_steps += num_frames;
    } else {
        const int64_t target_us = self->paused_position_us + (int64_t)num_frames * frame_duration_us(self);
        request_seek(self, target_us);
    }
}

void player_set_paused(player *self, bool paused) {
    paused = paused != false;
    if (paused == self->paused)
        return;

    if (paused) {
        self->paused_position_us = (int64_t)llround(player_get_position_seconds(self) * 1e6);
        self->paused = true;
        self->paused_needs_frame = false;
        if (self->audio_client)
            self->audio_client->lpVtbl->Stop(self->audio_client);
    } else {
        self->paused = false;
        self->clock_anchor_position_us = self->paused_position_us;
        self->clock_anchor_time_us = monotonic_us();
        self->clock_started = true;
        self->pending_steps = 0;
        audio_reset(self, self->paused_position_us);
    }
}

bool player_is_paused(const player *self) {
    return self->paused;
}

void player_set_muted(player *self, bool muted) {
    self->muted = muted != false;
}

void player_set_volume(player *self, double volume) {
    self->volume = (float)clamp_double(volume, 0.0, 1.0);
}

int player_get_num_audio_tracks(const player *self) {
    return self->num_audio_tracks;
}

int player_get_audio_track_stream_index(const player *self, int track_index) {
    if (track_index < 0 || track_index >= self->num_audio_tracks)
        return -1;
    return self->audio_tracks[track_index].stream_index;
}

const char *player_get_audio_track_title(const player *self, int track_index) {
    if (track_index < 0 || track_index >= self->num_audio_tracks)
        return "";

    const AVStream *stream = self->format_ctx->streams[self->audio_tracks[track_index].stream_index];
    const AVDictionaryEntry *title = av_dict_get(stream->metadata, "title", NULL, 0);
    if (!title)
        title = av_dict_get(stream->metadata, "name", NULL, 0);
    return title ? title->value : "";
}

void player_set_audio_track_enabled(player *self, int track_index, bool enabled) {
    if (track_index < 0 || track_index >= self->num_audio_tracks)
        return;
    self->audio_tracks[track_index].enabled = enabled != false;
}

void player_set_audio_track_volume(player *self, int track_index, double volume) {
    if (track_index < 0 || track_index >= self->num_audio_tracks)
        return;
    self->audio_tracks[track_index].volume = (float)clamp_double(volume, 0.0, 1.0);
}

bool player_set_play_ranges(player *self, const player_range *ranges, int num_ranges) {
    for (int i = 0; i < num_ranges; ++i) {
        const bool valid = ranges[i].start_seconds >= 0.0 && ranges[i].end_seconds > ranges[i].start_seconds;
        const bool ordered = i == 0 || ranges[i].start_seconds >= ranges[i - 1].end_seconds;
        if (!valid || !ordered)
            return false;
    }

    player_range *items = NULL;
    if (num_ranges > 0) {
        items = malloc((size_t)num_ranges * sizeof(*items));
        if (!items)
            return false;
        memcpy(items, ranges, (size_t)num_ranges * sizeof(*items));
    }

    free(self->ranges);
    self->ranges = items;
    self->num_ranges = num_ranges;

    if (num_ranges > 0) {
        const int64_t position_us = (int64_t)llround(player_get_position_seconds(self) * 1e6);
        if (!position_in_play_ranges(self, position_us))
            request_seek(self, (int64_t)(ranges[0].start_seconds * 1e6));
    }
    return true;
}

#else

#define _GNU_SOURCE

#include "player.h"
#include "queue.h"
#include "utils.h"
#include "video_decoder.h"
#include "audio_mixer.h"
#include "volume.h"

#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libavutil/pixdesc.h>
#include <libavutil/pixfmt.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>

#include <pulse/simple.h>
#include <pulse/error.h>

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define AUDIO_OUTPUT_SAMPLE_RATE      48000
#define AUDIO_OUTPUT_CHANNELS         2
#define AUDIO_OUTPUT_BYTES_PER_SAMPLE 2
#define AUDIO_OUTPUT_BYTES_PER_FRAME  (AUDIO_OUTPUT_CHANNELS * AUDIO_OUTPUT_BYTES_PER_SAMPLE)
#define AUDIO_OUTPUT_TARGET_LATENCY_MS 100
#define AUDIO_WRITE_CHUNK_SAMPLES (AUDIO_OUTPUT_SAMPLE_RATE / 20)

#define AUDIO_PACKET_QUEUE_SIZE 512
#define VIDEO_PACKET_QUEUE_SIZE 256
#define VIDEO_FRAME_QUEUE_SIZE  8
#define MAX_FRAMES_PER_PACKET   8

#define WAITING_FOR_FRAME_UPDATE_INTERVAL_US (2 * 1000)
#define WAITING_FOR_CLOCK_UPDATE_INTERVAL_US (5 * 1000)
#define PAUSED_UPDATE_INTERVAL_US            (10 * 1000)
#define MAX_PRESENT_DELAY_US                 (10 * 1000)
#define MAX_FRAME_LATENESS_SEC               0.1
#define SEEK_END_MARGIN_SEC                  0.5
#define SEEK_SUPERSEDE_TIMEOUT_US            (250 * 1000)
#define SEEK_TARGET_TOLERANCE_US             1000
#define SEEK_BACKOFF_START_US                (1000 * 1000)
#define MAX_SEEK_ATTEMPTS                    8
#define VIDEO_SEEK_WAIT_INTERVAL_US          1000
#define AUDIO_SEEK_WAIT_INTERVAL_US          (10 * 1000)

typedef struct {
    bool enabled;
    audio_mixer mixer;
    pa_simple *pa;
    int64_t samples_written;
} audio_output;

typedef struct {
    queue audio_packets;
    queue video_packets;
    queue video_frames;
} player_queues;

typedef struct {
    pthread_t demuxer;
    pthread_t video_decoder;
    pthread_t audio;
    bool demuxer_started;
    bool video_decoder_started;
    bool audio_started;
    atomic_bool demuxer_reading;
} player_threads;

typedef struct {
    pthread_mutex_t mutex;
    bool valid;
    double sec;
    uint64_t updated_us;
} audio_clock;

typedef struct {
    bool started;
    double start_pts_sec;
    uint64_t start_us;
} video_clock;

typedef struct {
    bool pending;
    int64_t target_us;
    player_seek_mode mode;
} queued_seek;

typedef struct {
    bool frame_decoded;
    bool attempted;
    atomic_bool requested;
} software_fallback;

typedef struct {
    AVFrame *frames[MAX_FRAMES_PER_PACKET];
    int count;
    bool decoder_empty;
} decoded_video_frames;

typedef struct {
    pthread_mutex_t audio_mutex;
    pthread_mutex_t video_mutex;
    atomic_bool requested;
    _Atomic int64_t target_us;
    _Atomic player_seek_mode mode;
    _Atomic int64_t keyframe_limit_us;
    _Atomic unsigned int generation;
    _Atomic unsigned int packet_generation;
    atomic_bool first_frame_pending;
    _Atomic int64_t discard_frames_before_us;
    _Atomic uint64_t performed_at_us;
    queued_seek queued;
} seek_state;

typedef struct {
    AVFrame *last_frame_before_seek_target;
    AVFrame *last_frame;
    int64_t last_frame_position_us;
    bool drained;
    _Atomic int64_t end_of_stream_generation;
} video_decoding;

typedef struct {
    AVPacket *packet;
    queue *packet_queue;
    unsigned int generation;
    bool audio_drain_pending;
    bool end_of_file;
    bool read_interrupted;
} demuxer_state;

typedef struct {
    int64_t start_us;
    int64_t end_us;
} play_range;

typedef struct {
    play_range *items;
    int count;
} play_ranges;

typedef struct {
    int64_t presented_position_us;
    int pending_steps;
} frame_stepping;

struct player {
    renderer *renderer;

    AVFormatContext *format_ctx;
    AVStream *video_stream;
    int64_t duration_us;
    int64_t start_time_us;

    video_decoder video_decoder;
    software_fallback software_fallback;
    video_decoding decoding;
    struct SwsContext *sws;
    AVFrame *pending_video_frame;

    audio_output audio;
    player_queues queues;
    player_threads threads;
    atomic_bool quit;

    audio_clock audio_clock;
    video_clock video_clock;
    atomic_bool paused;
    double paused_clock_sec;
    atomic_bool muted;
    _Atomic float volume;

    seek_state seek;
    frame_stepping frame_stepping;
    play_ranges play_ranges;
};

static void free_packet(void *item) {
    AVPacket *packet = item;
    av_packet_free(&packet);
}

static void free_frame(void *item) {
    AVFrame *frame = item;
    av_frame_free(&frame);
}

static bool is_drain_packet(const AVPacket *packet) {
    return packet->size == 0 && !packet->data;
}

static int send_packet(AVCodecContext *codec_ctx, AVPacket *packet) {
    return avcodec_send_packet(codec_ctx, is_drain_packet(packet) ? NULL : packet);
}

static int64_t frame_timestamp(const AVFrame *frame) {
    return frame->pts != AV_NOPTS_VALUE ? frame->pts : frame->best_effort_timestamp;
}

static int64_t timestamp_to_position_us(player *self, int64_t timestamp, AVRational time_base) {
    return av_rescale_q(timestamp, time_base, AV_TIME_BASE_Q) - self->start_time_us;
}

static int64_t position_us_to_video_timestamp(player *self, int64_t position_us) {
    return av_rescale_q(position_us + self->start_time_us, AV_TIME_BASE_Q, self->video_stream->time_base);
}

static int64_t frame_position_us(player *self, const AVFrame *frame, AVRational time_base) {
    int64_t timestamp = frame_timestamp(frame);
    return timestamp == AV_NOPTS_VALUE ? AV_NOPTS_VALUE : timestamp_to_position_us(self, timestamp, time_base);
}

static double frame_seconds(player *self, const AVFrame *frame, AVRational time_base) {
    int64_t position_us = frame_position_us(self, frame, time_base);
    return position_us == AV_NOPTS_VALUE ? 0.0 : (double)position_us / 1e6;
}

static bool is_before_seek_target(player *self, const AVFrame *frame, AVRational time_base) {
    int64_t position_us = frame_position_us(self, frame, time_base);
    return position_us != AV_NOPTS_VALUE && position_us + SEEK_TARGET_TOLERANCE_US < atomic_load(&self->seek.discard_frames_before_us);
}

static bool is_after_seek_target(player *self, const AVFrame *frame, AVRational time_base) {
    int64_t position_us = frame_position_us(self, frame, time_base);
    return position_us != AV_NOPTS_VALUE && position_us - SEEK_TARGET_TOLERANCE_US > atomic_load(&self->seek.discard_frames_before_us);
}

static bool is_current_generation(player *self, unsigned int generation) {
    return !atomic_load(&self->seek.requested) && generation == atomic_load(&self->seek.generation);
}

static bool is_current_packet_generation(player *self, unsigned int generation) {
    return generation == atomic_load(&self->seek.packet_generation);
}

static void wait_while_seek_requested(player *self, unsigned int interval_us) {
    while (atomic_load(&self->seek.requested) && !atomic_load(&self->quit))
        usleep(interval_us);
}

static void reset_video_decoding(player *self) {
    av_frame_unref(self->decoding.last_frame_before_seek_target);
    av_frame_unref(self->decoding.last_frame);
    self->decoding.last_frame_position_us = AV_NOPTS_VALUE;
    self->decoding.drained = false;
}

static void start_video_clock(player *self, double pts_sec) {
    self->video_clock.start_pts_sec = pts_sec;
    self->video_clock.start_us = monotonic_us();
    self->video_clock.started = true;
}

static bool get_audio_clock_sec(player *self, double *clock_sec) {
    pthread_mutex_lock(&self->audio_clock.mutex);
    bool valid = self->audio_clock.valid;
    *clock_sec = self->audio_clock.sec + (double)(monotonic_us() - self->audio_clock.updated_us) / 1e6;
    pthread_mutex_unlock(&self->audio_clock.mutex);
    return valid;
}

static bool get_master_clock_sec(player *self, double *clock_sec) {
    if (atomic_load(&self->paused)) {
        *clock_sec = self->paused_clock_sec;
        return true;
    }
    if (self->audio.enabled && get_audio_clock_sec(self, clock_sec))
        return true;
    if (!self->video_clock.started)
        return false;
    *clock_sec = self->video_clock.start_pts_sec + (double)(monotonic_us() - self->video_clock.start_us) / 1e6;
    return true;
}

static double get_current_position_sec(player *self) {
    double clock_sec;
    return get_master_clock_sec(self, &clock_sec) ? fmax(clock_sec, 0.0) : 0.0;
}

static bool audio_should_idle(player *self) {
    return atomic_load(&self->paused) || atomic_load(&self->seek.first_frame_pending);
}

static bool is_audio_packet_before_seek_target(player *self, const AVPacket *packet) {
    const int track_index = audio_mixer_find_track(&self->audio.mixer, packet->stream_index);
    if (packet->pts == AV_NOPTS_VALUE || track_index < 0)
        return false;
    const AVRational time_base = self->audio.mixer.tracks[track_index].stream->time_base;
    return timestamp_to_position_us(self, packet->pts, time_base) + SEEK_TARGET_TOLERANCE_US < atomic_load(&self->seek.discard_frames_before_us);
}

static bool can_decode_audio_packet(player *self, const AVPacket *packet) {
    return !audio_should_idle(self) || is_audio_packet_before_seek_target(self, packet);
}

static void invalidate_audio_clock(player *self) {
    pthread_mutex_lock(&self->audio_clock.mutex);
    self->audio_clock.valid = false;
    pthread_mutex_unlock(&self->audio_clock.mutex);
}

static void update_audio_clock(player *self) {
    double origin_sec = 0.0;
    if (!audio_mixer_get_origin_seconds(&self->audio.mixer, &origin_sec))
        return;

    int err = 0;
    pa_usec_t latency_us = pa_simple_get_latency(self->audio.pa, &err);
    if (err != 0)
        latency_us = 0;
    double played_sec = (double)self->audio.samples_written / AUDIO_OUTPUT_SAMPLE_RATE - (double)latency_us / 1e6;

    pthread_mutex_lock(&self->audio_clock.mutex);
    self->audio_clock.sec = origin_sec + played_sec;
    self->audio_clock.updated_us = monotonic_us();
    self->audio_clock.valid = true;
    pthread_mutex_unlock(&self->audio_clock.mutex);
}

static void apply_volume(int16_t *samples, size_t num_samples, float volume) {
    if (volume >= 1.0f)
        return;

    const float gain = volume_to_gain(volume);
    for (size_t i = 0; i < num_samples; ++i) {
        samples[i] = (int16_t)lrintf((float)samples[i] * gain);
    }
}

static bool should_stop_audio_write(player *self) {
    return atomic_load(&self->quit) || atomic_load(&self->seek.requested) || atomic_load(&self->paused);
}

static void write_audio_samples(player *self, int16_t *samples, int num_samples) {
    const size_t size = (size_t)num_samples * AUDIO_OUTPUT_BYTES_PER_FRAME;
    if (atomic_load(&self->muted))
        memset(samples, 0, size);
    else
        apply_volume(samples, size / sizeof(int16_t), atomic_load(&self->volume));

    const size_t chunk_size = AUDIO_WRITE_CHUNK_SAMPLES * AUDIO_OUTPUT_BYTES_PER_FRAME;
    bool write_failed = false;
    for (size_t offset = 0; offset < size && !should_stop_audio_write(self); offset += chunk_size) {
        int err = 0;
        if (pa_simple_write(self->audio.pa, (const uint8_t*)samples + offset, FFMIN(chunk_size, size - offset), &err) < 0) {
            fprintf(stderr, "pa_simple_write failed: %s\n", pa_strerror(err));
            write_failed = true;
            break;
        }
    }

    self->audio.samples_written += num_samples;
    if (write_failed)
        invalidate_audio_clock(self);
    else
        update_audio_clock(self);
}

static int64_t audio_discard_before_us(player *self) {
    const int64_t discard_before_us = atomic_load(&self->seek.discard_frames_before_us);
    return discard_before_us == INT64_MIN ? INT64_MIN : discard_before_us - SEEK_TARGET_TOLERANCE_US;
}

static void decode_audio_packet(player *self, AVPacket *packet) {
    audio_mixer *mixer = &self->audio.mixer;
    if (is_drain_packet(packet))
        audio_mixer_drain(mixer, audio_discard_before_us(self));
    else
        audio_mixer_decode(mixer, audio_mixer_find_track(mixer, packet->stream_index), packet, audio_discard_before_us(self));

    int16_t *samples = NULL;
    int num_samples = 0;
    while (!atomic_load(&self->quit) && (num_samples = audio_mixer_mix(mixer, &samples)) > 0)
        write_audio_samples(self, samples, num_samples);
}

static void play_audio_packet_when_allowed(player *self, AVPacket *packet, unsigned int generation) {
    while (!atomic_load(&self->quit)) {
        if (atomic_load(&self->seek.requested) || (!can_decode_audio_packet(self, packet) && is_current_packet_generation(self, generation))) {
            usleep(AUDIO_SEEK_WAIT_INTERVAL_US);
            continue;
        }

        pthread_mutex_lock(&self->seek.audio_mutex);
        const bool current = is_current_packet_generation(self, generation);
        const bool allowed = current && !atomic_load(&self->seek.requested) && can_decode_audio_packet(self, packet);
        if (allowed)
            decode_audio_packet(self, packet);
        pthread_mutex_unlock(&self->seek.audio_mutex);

        if (allowed || !current)
            return;
    }
}

static void *audio_thread_main(void *arg) {
    player *self = arg;

    while (!atomic_load(&self->quit)) {
        unsigned int generation = 0;
        AVPacket *packet = queue_pop(&self->queues.audio_packets, &generation);
        if (!packet)
            break;

        play_audio_packet_when_allowed(self, packet, generation);
        av_packet_free(&packet);
    }

    int err = 0;
    pa_simple_drain(self->audio.pa, &err);
    return NULL;
}

/* avio_seek keeps the error of a read that was interrupted for a seek, and the demuxer later returns it in place of the end of file */
static void clear_interrupted_read(player *self) {
    AVIOContext *pb = self->format_ctx->pb;
    if (pb && pb->error == AVERROR_EXIT)
        pb->error = 0;
}

static bool seek_demuxer(player *self, int64_t position_us) {
    const int ret = av_seek_frame(self->format_ctx, self->video_stream->index, position_us_to_video_timestamp(self, position_us), AVSEEK_FLAG_BACKWARD);
    if (ret < 0)
        fprintf(stderr, "av_seek_frame failed (%d)\n", ret);
    return ret >= 0;
}

typedef enum {
    VIDEO_PACKET_OTHER,
    VIDEO_PACKET_KEYFRAME_BEFORE_TARGET,
    VIDEO_PACKET_AFTER_TARGET,
} video_packet_seek_position;

static int64_t video_packet_position_us(player *self, const AVPacket *packet) {
    const int64_t timestamp = packet->pts != AV_NOPTS_VALUE ? packet->pts : packet->dts;
    return timestamp == AV_NOPTS_VALUE ? AV_NOPTS_VALUE : timestamp_to_position_us(self, timestamp, self->video_stream->time_base);
}

static bool is_video_keyframe(player *self, const AVPacket *packet) {
    return packet->stream_index == self->video_stream->index && (packet->flags & AV_PKT_FLAG_KEY);
}

static video_packet_seek_position get_video_packet_seek_position(player *self, const AVPacket *packet, int64_t target_us) {
    if (packet->stream_index != self->video_stream->index)
        return VIDEO_PACKET_OTHER;

    const int64_t position_us = video_packet_position_us(self, packet);
    if ((packet->flags & AV_PKT_FLAG_KEY) && position_us != AV_NOPTS_VALUE)
        return position_us <= target_us ? VIDEO_PACKET_KEYFRAME_BEFORE_TARGET : VIDEO_PACKET_AFTER_TARGET;
    if (packet->dts != AV_NOPTS_VALUE && timestamp_to_position_us(self, packet->dts, self->video_stream->time_base) > target_us)
        return VIDEO_PACKET_AFTER_TARGET;
    return VIDEO_PACKET_OTHER;
}

static bool demuxer_reaches_keyframe_before(player *self, int64_t target_us) {
    AVPacket *packet = av_packet_alloc();
    video_packet_seek_position seek_position = VIDEO_PACKET_OTHER;
    while (packet && seek_position == VIDEO_PACKET_OTHER && av_read_frame(self->format_ctx, packet) >= 0) {
        seek_position = get_video_packet_seek_position(self, packet, target_us);
        av_packet_unref(packet);
    }
    av_packet_free(&packet);
    return seek_position == VIDEO_PACKET_KEYFRAME_BEFORE_TARGET;
}

static void seek_demuxer_to_keyframe_before(player *self, int64_t target_us) {
    int64_t position_us = target_us;
    int64_t backoff_us = SEEK_BACKOFF_START_US;
    for (int attempt = 1; attempt < MAX_SEEK_ATTEMPTS; attempt++) {
        if (!seek_demuxer(self, position_us))
            return;

        if (demuxer_reaches_keyframe_before(self, target_us) || position_us < 0)
            break;

        position_us -= backoff_us;
        backoff_us *= 2;
    }
    seek_demuxer(self, position_us);
}

static int64_t find_last_keyframe_at_or_before(player *self, int64_t target_us) {
    int64_t keyframe_us = AV_NOPTS_VALUE;
    video_packet_seek_position seek_position = VIDEO_PACKET_OTHER;
    AVPacket *packet = av_packet_alloc();
    while (packet && seek_position != VIDEO_PACKET_AFTER_TARGET && av_read_frame(self->format_ctx, packet) >= 0) {
        seek_position = get_video_packet_seek_position(self, packet, target_us + SEEK_TARGET_TOLERANCE_US);
        if (seek_position == VIDEO_PACKET_KEYFRAME_BEFORE_TARGET)
            keyframe_us = video_packet_position_us(self, packet);
        av_packet_unref(packet);
    }
    av_packet_free(&packet);
    return keyframe_us;
}

static int64_t find_first_keyframe_at_or_after(player *self, int64_t target_us) {
    int64_t keyframe_us = AV_NOPTS_VALUE;
    AVPacket *packet = av_packet_alloc();
    while (packet && keyframe_us == AV_NOPTS_VALUE && av_read_frame(self->format_ctx, packet) >= 0) {
        const int64_t position_us = is_video_keyframe(self, packet) ? video_packet_position_us(self, packet) : AV_NOPTS_VALUE;
        if (position_us != AV_NOPTS_VALUE && position_us + SEEK_TARGET_TOLERANCE_US >= target_us)
            keyframe_us = position_us;
        av_packet_unref(packet);
    }
    av_packet_free(&packet);
    return keyframe_us;
}

static bool is_keyframe_seek(player_seek_mode mode) {
    return mode == PLAYER_SEEK_KEYFRAME_BACKWARD || mode == PLAYER_SEEK_KEYFRAME_FORWARD;
}

static bool is_keyframe_within_limit(int64_t keyframe_us, int64_t limit_us, player_seek_mode mode) {
    if (mode == PLAYER_SEEK_KEYFRAME_FORWARD)
        return keyframe_us < limit_us;
    return keyframe_us + SEEK_TARGET_TOLERANCE_US >= limit_us;
}

static void reset_audio_output(player *self) {
    if (self->audio.enabled) {
        audio_mixer_flush(&self->audio.mixer);
        int err = 0;
        pa_simple_flush(self->audio.pa, &err);
        self->audio.samples_written = 0;
    }
    invalidate_audio_clock(self);
}

static void discard_pending_packets(demuxer_state *demuxer) {
    av_packet_free(&demuxer->packet);
    demuxer->packet_queue = NULL;
    demuxer->audio_drain_pending = false;
    demuxer->end_of_file = false;
    demuxer->read_interrupted = false;
}

static void reposition_demuxer(player *self, demuxer_state *demuxer, int64_t target_us) {
    queue_clear(&self->queues.audio_packets);
    queue_clear(&self->queues.video_packets);
    discard_pending_packets(demuxer);

    clear_interrupted_read(self);
    seek_demuxer_to_keyframe_before(self, target_us);

    avcodec_flush_buffers(self->video_decoder.codec_ctx);
    reset_video_decoding(self);
    atomic_fetch_add(&self->seek.packet_generation, 1);
}

typedef struct {
    player *player;
    int64_t from_us;
    int64_t target_us;
    bool reaches_target;
    bool has_keyframe_in_between;
} video_packet_scan;

static void scan_video_packet(const void *item, void *userdata) {
    const AVPacket *packet = item;
    video_packet_scan *scan = userdata;
    if (is_drain_packet(packet)) {
        scan->reaches_target = true;
        return;
    }

    const int64_t position_us = video_packet_position_us(scan->player, packet);
    if (position_us == AV_NOPTS_VALUE)
        return;

    if (position_us + SEEK_TARGET_TOLERANCE_US >= scan->target_us)
        scan->reaches_target = true;
    if ((packet->flags & AV_PKT_FLAG_KEY) && position_us > scan->from_us && position_us <= scan->target_us + SEEK_TARGET_TOLERANCE_US)
        scan->has_keyframe_in_between = true;
}

static bool demuxer_read_was_interrupted(const player *self, const demuxer_state *demuxer) {
    const AVIOContext *pb = self->format_ctx->pb;
    return demuxer->read_interrupted || (pb && pb->error == AVERROR_EXIT);
}

static bool can_continue_decoding_to(player *self, const demuxer_state *demuxer, int64_t target_us) {
    const video_decoding *decoding = &self->decoding;
    if (decoding->drained || !decoding->last_frame->buf[0] || decoding->last_frame_position_us == AV_NOPTS_VALUE)
        return false;
    if (target_us + SEEK_TARGET_TOLERANCE_US < decoding->last_frame_position_us)
        return false;

    video_packet_scan scan = {
        .player = self,
        .from_us = decoding->last_frame_position_us,
        .target_us = target_us,
        .reaches_target = demuxer->end_of_file,
    };
    queue_for_each(&self->queues.video_packets, scan_video_packet, &scan);
    if (demuxer->packet && demuxer->packet_queue == &self->queues.video_packets)
        scan_video_packet(demuxer->packet, &scan);
    return scan.reaches_target && !scan.has_keyframe_in_between;
}

typedef struct {
    player *player;
    int64_t target_us;
    int64_t show_position_us;
    bool has_frame_after_target;
} queued_frame_scan;

static void scan_queued_frame(const void *item, void *userdata) {
    queued_frame_scan *scan = userdata;
    const int64_t position_us = frame_position_us(scan->player, item, scan->player->video_stream->time_base);
    if (position_us == AV_NOPTS_VALUE)
        return;

    if (position_us <= scan->target_us + SEEK_TARGET_TOLERANCE_US)
        scan->show_position_us = position_us;
    else
        scan->has_frame_after_target = true;
}

static bool is_frame_before_shown_frame(const void *item, void *userdata) {
    const queued_frame_scan *scan = userdata;
    const int64_t position_us = frame_position_us(scan->player, item, scan->player->video_stream->time_base);
    return position_us != AV_NOPTS_VALUE && position_us < scan->show_position_us;
}

static bool show_queued_frame_at(player *self, int64_t target_us) {
    queued_frame_scan scan = { .player = self, .target_us = target_us, .show_position_us = AV_NOPTS_VALUE };
    queue_for_each(&self->queues.video_frames, scan_queued_frame, &scan);
    if (scan.show_position_us == AV_NOPTS_VALUE || !scan.has_frame_after_target)
        return false;

    queue_remove_if(&self->queues.video_frames, is_frame_before_shown_frame, &scan);
    av_frame_unref(self->decoding.last_frame_before_seek_target);
    return true;
}

static bool continue_decoding_to_seek_target(player *self) {
    AVFrame *previous = self->decoding.last_frame_before_seek_target;
    av_frame_unref(previous);
    return av_frame_ref(previous, self->decoding.last_frame) >= 0;
}

static int64_t find_keyframe_seek_target(player *self, int64_t target_us, player_seek_mode mode) {
    clear_interrupted_read(self);
    seek_demuxer_to_keyframe_before(self, target_us);

    const int64_t keyframe_us = mode == PLAYER_SEEK_KEYFRAME_FORWARD ? find_first_keyframe_at_or_after(self, target_us) : find_last_keyframe_at_or_before(self, target_us);
    if (keyframe_us == AV_NOPTS_VALUE || !is_keyframe_within_limit(keyframe_us, atomic_load(&self->seek.keyframe_limit_us), mode))
        return target_us;
    return keyframe_us;
}

static void perform_seek(player *self, demuxer_state *demuxer) {
    int64_t target_us = atomic_load(&self->seek.target_us);
    const player_seek_mode mode = atomic_load(&self->seek.mode);

    pthread_mutex_lock(&self->seek.video_mutex);
    pthread_mutex_lock(&self->seek.audio_mutex);

    const bool reposition_required = is_keyframe_seek(mode) || demuxer_read_was_interrupted(self, demuxer);
    if (is_keyframe_seek(mode)) {
        target_us = find_keyframe_seek_target(self, target_us, mode);
        atomic_store(&self->seek.target_us, target_us);
    }

    bool shows_keyframe = false;
    if (reposition_required || !show_queued_frame_at(self, target_us)) {
        queue_clear(&self->queues.video_frames);
        if (reposition_required || !can_continue_decoding_to(self, demuxer, target_us) || !continue_decoding_to_seek_target(self)) {
            reposition_demuxer(self, demuxer, target_us);
            shows_keyframe = mode == PLAYER_SEEK_FAST;
        }
        atomic_fetch_add(&self->seek.generation, 1);
    }
    reset_audio_output(self);

    atomic_store(&self->seek.first_frame_pending, true);
    atomic_store(&self->seek.discard_frames_before_us, shows_keyframe ? INT64_MIN : target_us);
    atomic_store(&self->seek.performed_at_us, monotonic_us());
    atomic_store(&self->seek.requested, false);

    pthread_mutex_unlock(&self->seek.audio_mutex);
    pthread_mutex_unlock(&self->seek.video_mutex);
}

static queue *packet_queue_for_stream(player *self, int stream_index) {
    if (stream_index == self->video_stream->index)
        return &self->queues.video_packets;
    if (self->audio.enabled && audio_mixer_find_track(&self->audio.mixer, stream_index) >= 0)
        return &self->queues.audio_packets;
    return NULL;
}

static int interrupt_superseded_read(void *opaque) {
    player *self = opaque;
    return atomic_load(&self->quit) || (atomic_load(&self->threads.demuxer_reading) && atomic_load(&self->seek.requested));
}

static int read_packet(player *self, AVPacket *packet) {
    atomic_store(&self->threads.demuxer_reading, true);
    const int ret = av_read_frame(self->format_ctx, packet);
    atomic_store(&self->threads.demuxer_reading, false);
    return ret;
}

static void set_pending_packet(player *self, demuxer_state *demuxer, AVPacket *packet, queue *packet_queue) {
    demuxer->packet = packet;
    demuxer->packet_queue = packet_queue;
    demuxer->generation = atomic_load(&self->seek.packet_generation);
}

static bool set_pending_drain_packet(player *self, demuxer_state *demuxer, queue *packet_queue) {
    AVPacket *packet = av_packet_alloc();
    if (!packet)
        return false;

    set_pending_packet(self, demuxer, packet, packet_queue);
    return true;
}

static bool read_next_packet(player *self, demuxer_state *demuxer) {
    AVPacket *packet = av_packet_alloc();
    if (!packet)
        return false;

    if (read_packet(self, packet) < 0) {
        av_packet_free(&packet);
        if (atomic_load(&self->seek.requested)) {
            demuxer->read_interrupted = true;
            return true;
        }

        demuxer->end_of_file = true;
        demuxer->audio_drain_pending = self->audio.enabled;
        return set_pending_drain_packet(self, demuxer, &self->queues.video_packets);
    }

    queue *packet_queue = packet_queue_for_stream(self, packet->stream_index);
    if (packet_queue)
        set_pending_packet(self, demuxer, packet, packet_queue);
    else
        av_packet_free(&packet);
    return true;
}

static queue_push_result push_pending_packet(player *self, demuxer_state *demuxer) {
    const queue_push_result result = queue_push_interruptible(demuxer->packet_queue, demuxer->packet, demuxer->generation, &self->seek.requested);
    if (result != QUEUE_PUSH_INTERRUPTED) {
        demuxer->packet = NULL;
        demuxer->packet_queue = NULL;
    }
    return result;
}

static void *demuxer_thread_main(void *arg) {
    player *self = arg;
    demuxer_state demuxer = {0};

    while (!atomic_load(&self->quit)) {
        if (atomic_load(&self->seek.requested)) {
            perform_seek(self, &demuxer);
            continue;
        }

        if (demuxer.packet) {
            if (push_pending_packet(self, &demuxer) == QUEUE_PUSH_FINISHED)
                break;
            continue;
        }

        if (demuxer.audio_drain_pending) {
            demuxer.audio_drain_pending = false;
            if (!set_pending_drain_packet(self, &demuxer, &self->queues.audio_packets))
                break;
            continue;
        }

        if (demuxer.end_of_file) {
            queue_wait_until_interrupted(&self->queues.video_packets, &self->seek.requested);
            continue;
        }

        if (!read_next_packet(self, &demuxer))
            break;
    }

    av_packet_free(&demuxer.packet);
    queue_finish(&self->queues.video_packets);
    queue_finish(&self->queues.audio_packets);
    return NULL;
}

static bool is_jpeg_range_format(int format) {
    return format == AV_PIX_FMT_YUVJ420P || format == AV_PIX_FMT_YUVJ422P || format == AV_PIX_FMT_YUVJ444P
        || format == AV_PIX_FMT_YUVJ440P || format == AV_PIX_FMT_YUVJ411P;
}

static bool convert_to_renderable_frame(player *self, AVFrame *dst, const AVFrame *src) {
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(src->format);
    if (!desc)
        return false;

    const bool chroma_subsampled = desc->log2_chroma_w > 0 || desc->log2_chroma_h > 0;
    const bool high_bit_depth = desc->comp[0].depth > 8;
    if (chroma_subsampled)
        dst->format = high_bit_depth ? AV_PIX_FMT_P010LE : AV_PIX_FMT_NV12;
    else
        dst->format = high_bit_depth ? AV_PIX_FMT_YUV444P16LE : AV_PIX_FMT_YUV444P;
    dst->width  = src->width;
    dst->height = src->height;

    self->sws = sws_getCachedContext(self->sws, src->width, src->height, src->format,
                                     dst->width, dst->height, dst->format,
                                     SWS_BILINEAR, NULL, NULL, NULL);
    if (!self->sws) {
        fprintf(stderr, "failed to create swscale context for %s\n", desc->name);
        return false;
    }
    if (av_frame_get_buffer(dst, 0) < 0)
        return false;
    if (av_frame_copy_props(dst, src) < 0)
        return false;
    if (sws_scale(self->sws, (const uint8_t *const *)src->data, src->linesize, 0, src->height,
                  dst->data, dst->linesize) < 0)
        return false;

    if (desc->flags & AV_PIX_FMT_FLAG_RGB) {
        dst->colorspace = AVCOL_SPC_SMPTE170M;
        dst->color_range = AVCOL_RANGE_MPEG;
    }
    return true;
}

static void fill_unspecified_color_props_from_stream(const AVCodecParameters *stream_params, AVFrame *frame) {
    if (frame->color_primaries == AVCOL_PRI_UNSPECIFIED) frame->color_primaries = stream_params->color_primaries;
    if (frame->color_trc == AVCOL_TRC_UNSPECIFIED)       frame->color_trc = stream_params->color_trc;
    if (frame->colorspace == AVCOL_SPC_UNSPECIFIED)      frame->colorspace = stream_params->color_space;
    if (frame->color_range == AVCOL_RANGE_UNSPECIFIED)   frame->color_range = stream_params->color_range;
}

static AVFrame *take_renderable_frame(player *self, AVFrame *decoded) {
    AVFrame *frame = av_frame_alloc();
    if (frame && renderer_can_render_format(decoded->format)) {
        av_frame_move_ref(frame, decoded);
        return frame;
    }
    if (frame && !convert_to_renderable_frame(self, frame, decoded))
        av_frame_free(&frame);
    av_frame_unref(decoded);
    return frame;
}

static bool is_decode_error(int ret) {
    return ret < 0 && ret != AVERROR(EAGAIN) && ret != AVERROR_EOF;
}

static void request_software_fallback(player *self) {
    if (video_decoder_is_hardware(&self->video_decoder) && !self->software_fallback.attempted)
        atomic_store(&self->software_fallback.requested, true);
}

static void request_software_fallback_on_decode_error(player *self, int ret) {
    if (is_decode_error(ret) && !self->software_fallback.frame_decoded && !video_decoder_hw_pix_fmt_unavailable(&self->video_decoder))
        request_software_fallback(self);
}

static void add_renderable_frame(player *self, AVFrame *decoded, decoded_video_frames *out) {
    fill_unspecified_color_props_from_stream(self->video_stream->codecpar, decoded);
    if (is_jpeg_range_format(decoded->format))
        decoded->color_range = AVCOL_RANGE_JPEG;
    AVFrame *frame = take_renderable_frame(self, decoded);
    if (frame)
        out->frames[out->count++] = frame;
}

static void remember_last_decoded_frame(player *self, const AVFrame *frame) {
    video_decoding *decoding = &self->decoding;
    av_frame_unref(decoding->last_frame);
    decoding->last_frame_position_us = av_frame_ref(decoding->last_frame, frame) >= 0 ? frame_position_us(self, frame, self->video_stream->time_base) : AV_NOPTS_VALUE;
}

static void receive_video_frames(player *self, AVFrame *decoded, decoded_video_frames *out) {
    AVFrame *previous = self->decoding.last_frame_before_seek_target;
    while (out->count + 2 <= MAX_FRAMES_PER_PACKET) {
        const int ret = avcodec_receive_frame(self->video_decoder.codec_ctx, decoded);
        if (ret < 0) {
            request_software_fallback_on_decode_error(self, ret);
            out->decoder_empty = true;
            return;
        }

        self->software_fallback.frame_decoded = true;
        remember_last_decoded_frame(self, decoded);
        if (is_before_seek_target(self, decoded, self->video_stream->time_base)) {
            av_frame_unref(previous);
            av_frame_move_ref(previous, decoded);
            continue;
        }

        if (previous->buf[0] && is_after_seek_target(self, decoded, self->video_stream->time_base))
            add_renderable_frame(self, previous, out);
        av_frame_unref(previous);
        add_renderable_frame(self, decoded, out);
    }
}

static void add_last_frame_before_seek_target(player *self, decoded_video_frames *out) {
    if (self->decoding.last_frame_before_seek_target->buf[0])
        add_renderable_frame(self, self->decoding.last_frame_before_seek_target, out);
}

static void decode_video_packet(player *self, AVPacket *packet, AVFrame *decoded, decoded_video_frames *out) {
    if (is_drain_packet(packet))
        self->decoding.drained = true;
    request_software_fallback_on_decode_error(self, send_packet(self->video_decoder.codec_ctx, packet));
    receive_video_frames(self, decoded, out);
}

static void free_decoded_video_frames(decoded_video_frames *decoded) {
    for (int i = 0; i < decoded->count; i++)
        av_frame_free(&decoded->frames[i]);
    *decoded = (decoded_video_frames){0};
}

static void decode_video_packet_with_software_fallback(player *self, AVPacket *packet, AVFrame *decoded, decoded_video_frames *out) {
    decode_video_packet(self, packet, decoded, out);
    if (!video_decoder_hw_pix_fmt_unavailable(&self->video_decoder) || self->software_fallback.attempted)
        return;

    fprintf(stderr, "[player] hardware video decoding is not possible for this video, falling back to software decoding\n");
    self->software_fallback.attempted = true;
    if (!video_decoder_fall_back_to_software(&self->video_decoder, self->video_stream))
        return;

    reset_video_decoding(self);
    free_decoded_video_frames(out);
    decode_video_packet(self, packet, decoded, out);
}

static void push_video_frames(player *self, decoded_video_frames *decoded, unsigned int generation) {
    bool queue_open = true;
    for (int i = 0; i < decoded->count; i++) {
        const bool stale = generation != atomic_load(&self->seek.generation) || atomic_load(&self->quit);
        if (stale || !queue_open)
            av_frame_free(&decoded->frames[i]);
        else
            queue_open = queue_push(&self->queues.video_frames, decoded->frames[i], generation);
    }
}

static void *video_decoder_thread_main(void *arg) {
    player *self = arg;
    AVFrame *decoded = av_frame_alloc();

    while (!atomic_load(&self->quit)) {
        unsigned int packet_generation = 0;
        AVPacket *packet = queue_pop(&self->queues.video_packets, &packet_generation);
        if (!packet)
            break;

        const bool drain = is_drain_packet(packet);
        bool packet_sent = false;
        bool more_frames = true;
        while (more_frames && !atomic_load(&self->quit)) {
            wait_while_seek_requested(self, VIDEO_SEEK_WAIT_INTERVAL_US);
            decoded_video_frames out = {0};

            pthread_mutex_lock(&self->seek.video_mutex);
            if (atomic_load(&self->seek.requested)) {
                pthread_mutex_unlock(&self->seek.video_mutex);
                continue;
            }

            const unsigned int frame_generation = atomic_load(&self->seek.generation);
            const bool decode = is_current_packet_generation(self, packet_generation) && !atomic_load(&self->software_fallback.requested);
            if (decode) {
                if (packet_sent)
                    receive_video_frames(self, decoded, &out);
                else
                    decode_video_packet_with_software_fallback(self, packet, decoded, &out);

                if (drain && out.decoder_empty)
                    add_last_frame_before_seek_target(self, &out);
            }
            pthread_mutex_unlock(&self->seek.video_mutex);

            const bool end_of_stream = decode && drain && out.decoder_empty;
            packet_sent = true;
            more_frames = decode && drain && !out.decoder_empty;
            push_video_frames(self, &out, frame_generation);
            if (end_of_stream)
                atomic_store(&self->decoding.end_of_stream_generation, frame_generation);
        }
        av_packet_free(&packet);
    }

    av_frame_free(&decoded);
    queue_finish(&self->queues.video_frames);
    return NULL;
}

static bool open_pulse_audio(audio_output *audio) {
    const pa_sample_spec sample_spec = {
        .format   = PA_SAMPLE_S16LE,
        .rate     = AUDIO_OUTPUT_SAMPLE_RATE,
        .channels = AUDIO_OUTPUT_CHANNELS,
    };
    const pa_buffer_attr buffer_attr = {
        .maxlength = (uint32_t)-1,
        .tlength   = AUDIO_OUTPUT_SAMPLE_RATE * AUDIO_OUTPUT_BYTES_PER_FRAME * AUDIO_OUTPUT_TARGET_LATENCY_MS / 1000,
        .prebuf    = (uint32_t)-1,
        .minreq    = (uint32_t)-1,
        .fragsize  = (uint32_t)-1,
    };

    int err = 0;
    audio->pa = pa_simple_new(NULL, "gsr-video-player", PA_STREAM_PLAYBACK, NULL,
                              "playback", &sample_spec, NULL, &buffer_attr, &err);
    if (!audio->pa) {
        fprintf(stderr, "pa_simple_new failed: %s\n", pa_strerror(err));
        return false;
    }
    return true;
}

static void close_audio(audio_output *audio) {
    if (audio->pa)
        pa_simple_free(audio->pa);
    audio->pa = NULL;
    audio_mixer_deinit(&audio->mixer);
    audio->enabled = false;
}

static void start_audio(player *self) {
    if (!audio_mixer_init(&self->audio.mixer, self->format_ctx, self->start_time_us, AUDIO_OUTPUT_SAMPLE_RATE, AUDIO_OUTPUT_CHANNELS))
        return;

    if (!open_pulse_audio(&self->audio)) {
        fprintf(stderr, "audio setup failed, continuing without audio\n");
        close_audio(&self->audio);
        return;
    }

    self->audio.enabled = true;
    if (pthread_create(&self->threads.audio, NULL, audio_thread_main, self) != 0) {
        fprintf(stderr, "failed to start audio thread\n");
        close_audio(&self->audio);
        return;
    }
    self->threads.audio_started = true;
}

static bool open_input(player *self, const char *filepath, const char **error) {
    self->format_ctx = avformat_alloc_context();
    if (!self->format_ctx) {
        *error = "out of memory";
        return false;
    }
    self->format_ctx->interrupt_callback = (AVIOInterruptCB){ .callback = interrupt_superseded_read, .opaque = self };

    if (avformat_open_input(&self->format_ctx, filepath, NULL, NULL) < 0) {
        *error = "failed to open file";
        return false;
    }
    if (avformat_find_stream_info(self->format_ctx, NULL) < 0) {
        *error = "failed to find stream info";
        return false;
    }

    const int video_stream_index = av_find_best_stream(self->format_ctx, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    if (video_stream_index < 0) {
        *error = "file has no video stream";
        return false;
    }
    self->video_stream = self->format_ctx->streams[video_stream_index];

    self->duration_us = self->format_ctx->duration > 0 ? self->format_ctx->duration : 0;
    self->start_time_us = self->format_ctx->start_time != AV_NOPTS_VALUE ? self->format_ctx->start_time : 0;
    return true;
}

static bool start_decoding_threads(player *self) {
    if (pthread_create(&self->threads.video_decoder, NULL, video_decoder_thread_main, self) != 0)
        return false;
    self->threads.video_decoder_started = true;

    if (pthread_create(&self->threads.demuxer, NULL, demuxer_thread_main, self) != 0)
        return false;
    self->threads.demuxer_started = true;
    return true;
}

player *player_create(const char *filepath, const gpu_device *gpu, egl_context *egl, const char **error) {
    player *self = calloc(1, sizeof(*self));
    if (!self) {
        *error = "out of memory";
        return NULL;
    }

    pthread_mutex_init(&self->audio_clock.mutex, NULL);
    pthread_mutex_init(&self->seek.audio_mutex, NULL);
    pthread_mutex_init(&self->seek.video_mutex, NULL);
    queue_init(&self->queues.audio_packets, AUDIO_PACKET_QUEUE_SIZE, free_packet);
    queue_init(&self->queues.video_packets, VIDEO_PACKET_QUEUE_SIZE, free_packet);
    queue_init(&self->queues.video_frames, VIDEO_FRAME_QUEUE_SIZE, free_frame);
    atomic_store(&self->seek.discard_frames_before_us, INT64_MIN);
    atomic_store(&self->seek.first_frame_pending, true);
    atomic_store(&self->volume, 1.0f);

    self->decoding.last_frame_before_seek_target = av_frame_alloc();
    self->decoding.last_frame = av_frame_alloc();
    self->decoding.last_frame_position_us = AV_NOPTS_VALUE;
    atomic_store(&self->decoding.end_of_stream_generation, -1);
    self->frame_stepping.presented_position_us = AV_NOPTS_VALUE;
    if (!self->decoding.last_frame_before_seek_target || !self->decoding.last_frame) {
        *error = "out of memory";
        goto fail;
    }

    if (!open_input(self, filepath, error))
        goto fail;

    if (!video_decoder_open(&self->video_decoder, self->video_stream, gpu)) {
        *error = "failed to open video decoder";
        goto fail;
    }

    self->renderer = renderer_create(egl, self->video_decoder.va_display,
                                     video_decoder_get_cuda_loader(&self->video_decoder), self->video_decoder.cuda_ctx);
    if (!self->renderer) {
        *error = "failed to create video renderer";
        goto fail;
    }

    start_audio(self);

    if (!start_decoding_threads(self)) {
        *error = "failed to start decoding threads";
        goto fail;
    }
    return self;

fail:
    player_destroy(self);
    return NULL;
}

void player_destroy(player *self) {
    if (!self)
        return;

    atomic_store(&self->quit, true);
    queue_finish(&self->queues.video_frames);
    queue_finish(&self->queues.video_packets);
    queue_finish(&self->queues.audio_packets);

    if (self->threads.demuxer_started)
        pthread_join(self->threads.demuxer, NULL);
    if (self->threads.video_decoder_started)
        pthread_join(self->threads.video_decoder, NULL);
    if (self->threads.audio_started)
        pthread_join(self->threads.audio, NULL);

    queue_deinit(&self->queues.audio_packets);
    queue_deinit(&self->queues.video_packets);
    queue_deinit(&self->queues.video_frames);

    close_audio(&self->audio);
    av_frame_free(&self->pending_video_frame);
    av_frame_free(&self->decoding.last_frame_before_seek_target);
    av_frame_free(&self->decoding.last_frame);
    renderer_destroy(self->renderer);
    video_decoder_close(&self->video_decoder);
    sws_freeContext(self->sws);
    avformat_close_input(&self->format_ctx);

    pthread_mutex_destroy(&self->audio_clock.mutex);
    pthread_mutex_destroy(&self->seek.audio_mutex);
    pthread_mutex_destroy(&self->seek.video_mutex);
    free(self->play_ranges.items);
    free(self);
}

void player_get_video_size(const player *self, int *width, int *height) {
    *width = self->video_stream->codecpar->width;
    *height = self->video_stream->codecpar->height;
}

double player_get_duration_seconds(const player *self) {
    return (double)self->duration_us / 1e6;
}

static bool is_seeking(player *self) {
    return atomic_load(&self->seek.requested) || atomic_load(&self->seek.first_frame_pending);
}

double player_get_position_seconds(player *self) {
    if (self->seek.queued.pending)
        return (double)self->seek.queued.target_us / 1e6;
    if (is_seeking(self))
        return (double)atomic_load(&self->seek.target_us) / 1e6;

    const double position_seconds = get_current_position_sec(self);
    return self->duration_us > 0 ? fmin(position_seconds, player_get_duration_seconds(self)) : position_seconds;
}

static void present_frame(player *self, AVFrame *frame, const render_target *target) {
    self->frame_stepping.presented_position_us = frame_position_us(self, frame, self->video_stream->time_base);
    if (renderer_set_frame(self->renderer, frame))
        renderer_draw(self->renderer, target);
}

static double present_pending_frame_and_start_clock(player *self, const render_target *target) {
    const double pts_sec = frame_seconds(self, self->pending_video_frame, self->video_stream->time_base);
    start_video_clock(self, pts_sec);
    present_frame(self, self->pending_video_frame, target);
    av_frame_free(&self->pending_video_frame);
    atomic_store(&self->seek.first_frame_pending, false);
    return pts_sec;
}

static bool take_pending_video_frame(player *self) {
    while (!self->pending_video_frame) {
        unsigned int generation = 0;
        AVFrame *frame = queue_try_pop(&self->queues.video_frames, &generation);
        if (!frame)
            return false;

        if (is_current_generation(self, generation))
            self->pending_video_frame = frame;
        else
            av_frame_free(&frame);
    }
    return true;
}

static void queue_seek(player *self, int64_t target_us, player_seek_mode mode);
static void start_seek(player *self, int64_t target_us, player_seek_mode mode);
static void pause_playback(player *self);

static const play_range *find_play_range_ending_after(const player *self, int64_t position_us) {
    for (int i = 0; i < self->play_ranges.count; ++i) {
        if (self->play_ranges.items[i].end_us + SEEK_TARGET_TOLERANCE_US >= position_us)
            return &self->play_ranges.items[i];
    }
    return NULL;
}

static bool is_in_play_range(const play_range *range, int64_t position_us) {
    return range && position_us + SEEK_TARGET_TOLERANCE_US >= range->start_us;
}

static bool is_in_play_ranges(const player *self, int64_t position_us) {
    return self->play_ranges.count == 0 || is_in_play_range(find_play_range_ending_after(self, position_us), position_us);
}

static int64_t get_keyframe_limit_us(const player *self, int64_t target_us, player_seek_mode mode) {
    const bool forward = mode == PLAYER_SEEK_KEYFRAME_FORWARD;
    const play_range *range = find_play_range_ending_after(self, target_us);
    if (!is_in_play_range(range, target_us))
        return forward ? INT64_MAX : INT64_MIN;
    return forward ? range->end_us : range->start_us;
}

static int64_t get_loop_start_us(const player *self) {
    return self->play_ranges.count > 0 ? self->play_ranges.items[0].start_us : 0;
}

static int64_t get_loop_end_us(const player *self) {
    if (self->play_ranges.count == 0)
        return self->duration_us;
    return FFMIN(self->play_ranges.items[self->play_ranges.count - 1].end_us, self->duration_us);
}

static bool skip_pending_frame_outside_play_ranges(player *self) {
    if (self->play_ranges.count == 0)
        return false;

    const int64_t position_us = frame_position_us(self, self->pending_video_frame, self->video_stream->time_base);
    const play_range *range = find_play_range_ending_after(self, position_us);
    if (position_us == AV_NOPTS_VALUE || is_in_play_range(range, position_us))
        return false;

    av_frame_free(&self->pending_video_frame);
    start_seek(self, range ? range->start_us : get_loop_start_us(self), PLAYER_SEEK_EXACT);
    return true;
}

static bool has_decoded_all_frames(player *self) {
    return atomic_load(&self->decoding.end_of_stream_generation) == atomic_load(&self->seek.generation);
}

static bool has_played_to_end(player *self) {
    double clock_sec;
    return get_master_clock_sec(self, &clock_sec) && clock_sec * 1e6 >= (double)get_loop_end_us(self);
}

static void move_into_play_ranges(player *self) {
    if (self->play_ranges.count == 0)
        return;

    const int64_t position_us = (int64_t)(self->paused_clock_sec * 1e6);
    const play_range *range = find_play_range_ending_after(self, position_us);
    if (!is_in_play_range(range, position_us))
        start_seek(self, range ? range->start_us : self->play_ranges.items[0].start_us, PLAYER_SEEK_EXACT);
}

static void move_audio_to_presented_frame(player *self) {
    pthread_mutex_lock(&self->seek.audio_mutex);
    reset_audio_output(self);
    atomic_store(&self->seek.discard_frames_before_us, self->frame_stepping.presented_position_us);
    pthread_mutex_unlock(&self->seek.audio_mutex);
}

static void step_frames_forward(player *self, const render_target *target) {
    while (self->frame_stepping.pending_steps > 0 && take_pending_video_frame(self)) {
        const int64_t position_us = frame_position_us(self, self->pending_video_frame, self->video_stream->time_base);
        if (position_us != AV_NOPTS_VALUE && !is_in_play_ranges(self, position_us)) {
            av_frame_free(&self->pending_video_frame);
            const play_range *next_range = find_play_range_ending_after(self, position_us);
            if (next_range) {
                --self->frame_stepping.pending_steps;
                queue_seek(self, next_range->start_us, PLAYER_SEEK_EXACT);
            } else {
                self->frame_stepping.pending_steps = 0;
            }
            return;
        }

        if (--self->frame_stepping.pending_steps > 0) {
            av_frame_free(&self->pending_video_frame);
        } else {
            self->paused_clock_sec = present_pending_frame_and_start_clock(self, target);
            move_audio_to_presented_frame(self);
        }
    }
}

static int64_t get_previous_frame_seek_target_us(const player *self, int64_t presented_position_us) {
    const int64_t previous_frame_us = presented_position_us - 2 * SEEK_TARGET_TOLERANCE_US - 1;
    if (self->play_ranges.count == 0)
        return previous_frame_us;

    const play_range *range = find_play_range_ending_after(self, presented_position_us);
    if (range && presented_position_us > range->start_us + SEEK_TARGET_TOLERANCE_US)
        return FFMAX(previous_frame_us, range->start_us);

    const int range_index = range ? (int)(range - self->play_ranges.items) : self->play_ranges.count;
    if (range_index == 0)
        return -1;
    return self->play_ranges.items[range_index - 1].end_us;
}

static void step_frame_backward(player *self) {
    const int64_t presented_position_us = self->frame_stepping.presented_position_us;
    const int64_t target_us = presented_position_us == AV_NOPTS_VALUE ? -1 : get_previous_frame_seek_target_us(self, presented_position_us);
    if (target_us < 0) {
        self->frame_stepping.pending_steps = 0;
        return;
    }

    ++self->frame_stepping.pending_steps;
    queue_seek(self, target_us, PLAYER_SEEK_EXACT);
}

static uint64_t update_paused(player *self, const render_target *target) {
    if (atomic_load(&self->seek.first_frame_pending)) {
        if (take_pending_video_frame(self))
            self->paused_clock_sec = present_pending_frame_and_start_clock(self, target);
        return PAUSED_UPDATE_INTERVAL_US;
    }

    if (self->seek.queued.pending)
        return PAUSED_UPDATE_INTERVAL_US;

    if (self->frame_stepping.pending_steps > 0)
        step_frames_forward(self, target);
    else if (self->frame_stepping.pending_steps < 0)
        step_frame_backward(self);
    return PAUSED_UPDATE_INTERVAL_US;
}

static uint64_t update_playing(player *self, const render_target *target) {
    const bool decoded_all_frames = has_decoded_all_frames(self);
    if (!take_pending_video_frame(self)) {
        if (decoded_all_frames && has_played_to_end(self))
            start_seek(self, get_loop_start_us(self), PLAYER_SEEK_EXACT);
        return WAITING_FOR_FRAME_UPDATE_INTERVAL_US;
    }

    if (atomic_load(&self->seek.first_frame_pending)) {
        present_pending_frame_and_start_clock(self, target);
        return 0;
    }

    const double pts_sec = frame_seconds(self, self->pending_video_frame, self->video_stream->time_base);
    if (!self->video_clock.started)
        start_video_clock(self, pts_sec);

    double clock_sec;
    if (!get_master_clock_sec(self, &clock_sec))
        return WAITING_FOR_CLOCK_UPDATE_INTERVAL_US;

    const double delay_sec = pts_sec - clock_sec;
    if (delay_sec > 0.001)
        return (uint64_t)fmin(delay_sec * 1e6, MAX_PRESENT_DELAY_US);

    if (skip_pending_frame_outside_play_ranges(self))
        return 0;

    if (delay_sec >= -MAX_FRAME_LATENESS_SEC)
        present_frame(self, self->pending_video_frame, target);
    av_frame_free(&self->pending_video_frame);
    return 0;
}

static void start_seek(player *self, int64_t target_us, player_seek_mode mode) {
    self->video_clock.started = false;
    atomic_store(&self->seek.target_us, target_us);
    atomic_store(&self->seek.mode, mode);
    atomic_store(&self->seek.keyframe_limit_us, get_keyframe_limit_us(self, target_us, mode));
    atomic_store(&self->seek.requested, true);

    if (atomic_load(&self->paused))
        self->paused_clock_sec = (double)target_us / 1e6;

    av_frame_free(&self->pending_video_frame);
    queue_wake(&self->queues.video_packets);
    queue_wake(&self->queues.audio_packets);
}

static bool is_previous_seek_in_progress(player *self) {
    if (atomic_load(&self->seek.requested))
        return true;
    return atomic_load(&self->seek.first_frame_pending) && monotonic_us() - atomic_load(&self->seek.performed_at_us) < SEEK_SUPERSEDE_TIMEOUT_US;
}

static void start_queued_seek(player *self) {
    if (!self->seek.queued.pending || is_previous_seek_in_progress(self))
        return;

    self->seek.queued.pending = false;
    start_seek(self, self->seek.queued.target_us, self->seek.queued.mode);
}

static void fall_back_to_software_decoding_when_requested(player *self) {
    if (!atomic_load(&self->software_fallback.requested))
        return;

    fprintf(stderr, "[player] hardware video decoding failed, falling back to software decoding\n");
    pthread_mutex_lock(&self->seek.video_mutex);
    atomic_store(&self->software_fallback.requested, false);
    self->software_fallback.attempted = true;
    const bool fell_back = video_decoder_fall_back_to_software(&self->video_decoder, self->video_stream);
    if (fell_back)
        reset_video_decoding(self);
    pthread_mutex_unlock(&self->seek.video_mutex);

    if (fell_back)
        start_seek(self, (int64_t)(player_get_position_seconds(self) * 1e6), PLAYER_SEEK_EXACT);
}

void player_update(player *self, const render_target *target, uint64_t *next_update_in_us) {
    fall_back_to_software_decoding_when_requested(self);
    start_queued_seek(self);
    if (atomic_load(&self->seek.requested))
        *next_update_in_us = WAITING_FOR_FRAME_UPDATE_INTERVAL_US;
    else if (atomic_load(&self->paused))
        *next_update_in_us = update_paused(self, target);
    else
        *next_update_in_us = update_playing(self, target);
}

static void queue_seek(player *self, int64_t target_us, player_seek_mode mode) {
    self->seek.queued.pending = true;
    self->seek.queued.target_us = target_us;
    self->seek.queued.mode = mode;
    start_queued_seek(self);
}

bool player_seek_to_seconds(player *self, double seconds, player_seek_mode mode) {
    if (self->duration_us <= 0)
        return false;

    self->frame_stepping.pending_steps = 0;
    queue_seek(self, llround(clamp_double(seconds, 0.0, player_get_duration_seconds(self)) * 1e6), mode);
    return true;
}

void player_step_frames(player *self, int num_frames) {
    if (num_frames == 0)
        return;

    if (!atomic_load(&self->paused))
        pause_playback(self);

    frame_stepping *stepping = &self->frame_stepping;
    const bool same_direction = (stepping->pending_steps > 0) == (num_frames > 0);
    stepping->pending_steps = same_direction ? stepping->pending_steps + num_frames : num_frames;
}

static int64_t get_play_ranges_duration_us(const player *self) {
    int64_t duration_us = 0;
    for (int i = 0; i < self->play_ranges.count; ++i) {
        duration_us += self->play_ranges.items[i].end_us - self->play_ranges.items[i].start_us;
    }
    return duration_us;
}

static int64_t play_ranges_position_to_offset_us(const player *self, int64_t position_us) {
    int64_t offset_us = 0;
    for (int i = 0; i < self->play_ranges.count && position_us > self->play_ranges.items[i].start_us; ++i) {
        const play_range *range = &self->play_ranges.items[i];
        offset_us += FFMIN(position_us, range->end_us) - range->start_us;
    }
    return offset_us;
}

static int64_t play_ranges_offset_to_position_us(const player *self, int64_t offset_us) {
    for (int i = 0; i < self->play_ranges.count; ++i) {
        const play_range *range = &self->play_ranges.items[i];
        if (offset_us < range->end_us - range->start_us)
            return range->start_us + offset_us;
        offset_us -= range->end_us - range->start_us;
    }
    return self->play_ranges.items[self->play_ranges.count - 1].end_us;
}

static int64_t get_relative_seek_target_us(const player *self, int64_t position_us, int64_t delta_us) {
    const bool has_play_ranges = self->play_ranges.count > 0;
    const int64_t duration_us = has_play_ranges ? get_play_ranges_duration_us(self) : self->duration_us;
    const int64_t end_margin_us = (int64_t)(SEEK_END_MARGIN_SEC * 1e6);
    const int64_t max_offset_us = duration_us > end_margin_us ? duration_us - end_margin_us : duration_us;
    const int64_t offset_us = has_play_ranges ? play_ranges_position_to_offset_us(self, position_us) : position_us;
    const int64_t target_offset_us = FFMIN(FFMAX(offset_us + delta_us, 0), max_offset_us);
    return has_play_ranges ? play_ranges_offset_to_position_us(self, target_offset_us) : target_offset_us;
}

static void queue_relative_seek(player *self, double seconds, player_seek_mode mode) {
    if (self->duration_us <= 0)
        return;

    const int64_t position_us = llround(player_get_position_seconds(self) * 1e6);
    self->frame_stepping.pending_steps = 0;
    queue_seek(self, get_relative_seek_target_us(self, position_us, llround(seconds * 1e6)), mode);
}

void player_seek_relative(player *self, double seconds) {
    queue_relative_seek(self, seconds, PLAYER_SEEK_EXACT);
}

void player_seek_relative_keyframe(player *self, double seconds) {
    queue_relative_seek(self, seconds, seconds < 0.0 ? PLAYER_SEEK_KEYFRAME_BACKWARD : PLAYER_SEEK_KEYFRAME_FORWARD);
}

static void resume_playback(player *self) {
    const double clock_sec = self->paused_clock_sec;

    pthread_mutex_lock(&self->audio_clock.mutex);
    self->audio_clock.sec = clock_sec;
    self->audio_clock.updated_us = monotonic_us();
    pthread_mutex_unlock(&self->audio_clock.mutex);

    if (self->video_clock.started)
        start_video_clock(self, clock_sec);
    atomic_store(&self->paused, false);
}

static void pause_playback(player *self) {
    self->paused_clock_sec = get_current_position_sec(self);
    atomic_store(&self->paused, true);

    if (self->audio.enabled) {
        int err = 0;
        pthread_mutex_lock(&self->seek.audio_mutex);
        pa_simple_flush(self->audio.pa, &err);
        pthread_mutex_unlock(&self->seek.audio_mutex);
    }
}

void player_set_paused(player *self, bool paused) {
    if (paused == atomic_load(&self->paused))
        return;

    if (paused) {
        pause_playback(self);
    } else {
        self->frame_stepping.pending_steps = 0;
        resume_playback(self);
        move_into_play_ranges(self);
    }
}

bool player_is_paused(const player *self) {
    return atomic_load(&self->paused);
}

void player_set_muted(player *self, bool muted) {
    atomic_store(&self->muted, muted);
}

void player_set_volume(player *self, double volume) {
    atomic_store(&self->volume, (float)clamp_double(volume, 0.0, 1.0));
}

int player_get_num_audio_tracks(const player *self) {
    return self->audio.enabled ? self->audio.mixer.num_tracks : 0;
}

int player_get_audio_track_stream_index(const player *self, int track_index) {
    if (track_index < 0 || track_index >= player_get_num_audio_tracks(self))
        return -1;
    return self->audio.mixer.tracks[track_index].stream->index;
}

const char *player_get_audio_track_title(const player *self, int track_index) {
    if (track_index < 0 || track_index >= player_get_num_audio_tracks(self))
        return "";

    const AVDictionary *metadata = self->audio.mixer.tracks[track_index].stream->metadata;
    const AVDictionaryEntry *title = av_dict_get(metadata, "title", NULL, 0);
    if (!title)
        title = av_dict_get(metadata, "name", NULL, 0);
    return title ? title->value : "";
}

void player_set_audio_track_enabled(player *self, int track_index, bool enabled) {
    audio_mixer_set_track_enabled(&self->audio.mixer, track_index, enabled);
}

void player_set_audio_track_volume(player *self, int track_index, double volume) {
    audio_mixer_set_track_volume(&self->audio.mixer, track_index, (float)volume);
}

bool player_set_play_ranges(player *self, const player_range *ranges, int num_ranges) {
    for (int i = 0; i < num_ranges; ++i) {
        const bool valid = ranges[i].start_seconds >= 0.0 && ranges[i].end_seconds > ranges[i].start_seconds;
        const bool ordered = i == 0 || ranges[i].start_seconds >= ranges[i - 1].end_seconds;
        if (!valid || !ordered)
            return false;
    }

    play_range *items = NULL;
    if (num_ranges > 0) {
        items = malloc((size_t)num_ranges * sizeof(play_range));
        if (!items)
            return false;
    }

    for (int i = 0; i < num_ranges; ++i) {
        items[i] = (play_range){ (int64_t)(ranges[i].start_seconds * 1e6), (int64_t)(ranges[i].end_seconds * 1e6) };
    }

    free(self->play_ranges.items);
    self->play_ranges = (play_ranges){ items, num_ranges };
    return true;
}

#endif
