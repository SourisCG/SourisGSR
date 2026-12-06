#include "audio_mixer.h"
#include "volume.h"

#include <libavutil/channel_layout.h>

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_TRACK_LAG_SECONDS 1
#define MAX_GAP_SECONDS_BEFORE_PADDING 0.1

static bool buffer_reserve(audio_mixer_buffer *buffer, int num_samples, int num_channels) {
    if (num_samples <= buffer->capacity_samples)
        return true;

    float *data = realloc(buffer->data, (size_t)num_samples * num_channels * sizeof(float));
    if (!data)
        return false;

    buffer->data = data;
    buffer->capacity_samples = num_samples;
    return true;
}

static bool open_track_decoder(audio_mixer_track *track) {
    const AVCodecParameters *codecpar = track->stream->codecpar;
    const AVCodec *codec = avcodec_find_decoder(codecpar->codec_id);
    if (!codec)
        return false;

    track->codec_ctx = avcodec_alloc_context3(codec);
    if (!track->codec_ctx || avcodec_parameters_to_context(track->codec_ctx, codecpar) < 0)
        return false;

    track->codec_ctx->pkt_timebase = track->stream->time_base;
    return avcodec_open2(track->codec_ctx, codec, NULL) >= 0;
}

static bool open_track_resampler(audio_mixer_track *track, const AVChannelLayout *input_layout, enum AVSampleFormat input_format, int input_sample_rate, int sample_rate, int num_channels) {
    audio_mixer_resampler_input *input = &track->swr_input;
    av_channel_layout_uninit(&input->layout);
    if (av_channel_layout_copy(&input->layout, input_layout) < 0 || input->layout.nb_channels == 0) {
        av_channel_layout_uninit(&input->layout);
        av_channel_layout_default(&input->layout, num_channels);
    }
    input->format = input_format;
    input->sample_rate = input_sample_rate;

    AVChannelLayout output_layout = {0};
    av_channel_layout_default(&output_layout, num_channels);

    const int result = swr_alloc_set_opts2(&track->swr,
                                           &output_layout, AV_SAMPLE_FMT_FLT, sample_rate,
                                           &input->layout, input->format, input->sample_rate,
                                           0, NULL);
    av_channel_layout_uninit(&output_layout);
    return result >= 0 && track->swr && swr_init(track->swr) >= 0;
}

static bool resampler_matches_frame(const audio_mixer_track *track, const AVFrame *frame) {
    const audio_mixer_resampler_input *input = &track->swr_input;
    return frame->format == input->format && frame->sample_rate == input->sample_rate
        && (frame->ch_layout.nb_channels == 0 || av_channel_layout_compare(&frame->ch_layout, &input->layout) == 0);
}

static void close_track(audio_mixer_track *track) {
    avcodec_free_context(&track->codec_ctx);
    swr_free(&track->swr);
    av_channel_layout_uninit(&track->swr_input.layout);
    if (track->fifo)
        av_audio_fifo_free(track->fifo);
    track->fifo = NULL;
}

static bool open_track(audio_mixer_track *track, const AVStream *stream, int sample_rate, int num_channels) {
    *track = (audio_mixer_track){ .stream = stream };
    atomic_store(&track->enabled, true);
    atomic_store(&track->gain, 1.0f);
    track->fifo = av_audio_fifo_alloc(AV_SAMPLE_FMT_FLT, num_channels, sample_rate);
    if (track->fifo && open_track_decoder(track)
        && open_track_resampler(track, &track->codec_ctx->ch_layout, track->codec_ctx->sample_fmt, track->codec_ctx->sample_rate, sample_rate, num_channels))
        return true;

    fprintf(stderr, "failed to open the decoder for audio stream %d, ignoring it\n", stream->index);
    close_track(track);
    return false;
}

static bool is_playable_audio_stream(const AVStream *stream) {
    return stream->codecpar->codec_type == AVMEDIA_TYPE_AUDIO && stream->codecpar->codec_id != AV_CODEC_ID_NONE;
}

bool audio_mixer_init(audio_mixer *self, const AVFormatContext *format_ctx, int64_t start_time_us, int sample_rate, int num_channels) {
    *self = (audio_mixer){
        .sample_rate = sample_rate,
        .num_channels = num_channels,
        .start_time_us = start_time_us,
    };

    self->tracks = calloc(format_ctx->nb_streams, sizeof(audio_mixer_track));
    self->frame = av_frame_alloc();
    if (!self->tracks || !self->frame) {
        audio_mixer_deinit(self);
        return false;
    }

    for (unsigned int i = 0; i < format_ctx->nb_streams; ++i) {
        const AVStream *stream = format_ctx->streams[i];
        if (is_playable_audio_stream(stream) && open_track(&self->tracks[self->num_tracks], stream, sample_rate, num_channels))
            ++self->num_tracks;
    }

    if (self->num_tracks == 0) {
        audio_mixer_deinit(self);
        return false;
    }
    return true;
}

void audio_mixer_deinit(audio_mixer *self) {
    for (int i = 0; i < self->num_tracks; ++i) {
        close_track(&self->tracks[i]);
    }
    free(self->tracks);
    av_frame_free(&self->frame);
    free(self->converted.data);
    free(self->silence.data);
    free(self->track_samples.data);
    free(self->mixed.data);
    free(self->output);
    *self = (audio_mixer){0};
}

int audio_mixer_find_track(const audio_mixer *self, int stream_index) {
    for (int i = 0; i < self->num_tracks; ++i) {
        if (self->tracks[i].stream->index == stream_index)
            return i;
    }
    return -1;
}

void audio_mixer_set_track_enabled(audio_mixer *self, int track_index, bool enabled) {
    if (track_index >= 0 && track_index < self->num_tracks)
        atomic_store(&self->tracks[track_index].enabled, enabled);
}

void audio_mixer_set_track_volume(audio_mixer *self, int track_index, float volume) {
    if (track_index >= 0 && track_index < self->num_tracks)
        atomic_store(&self->tracks[track_index].gain, volume_to_gain(volume));
}

static bool write_silence(audio_mixer *self, audio_mixer_track *track, int64_t num_samples) {
    const int chunk_size = self->sample_rate;
    if (!buffer_reserve(&self->silence, chunk_size, self->num_channels))
        return false;

    memset(self->silence.data, 0, (size_t)chunk_size * self->num_channels * sizeof(float));
    while (num_samples > 0) {
        const int chunk = (int)FFMIN(num_samples, chunk_size);
        void *data = self->silence.data;
        if (av_audio_fifo_write(track->fifo, &data, chunk) < chunk)
            return false;
        num_samples -= chunk;
    }
    return true;
}

static int64_t frame_position_us(const audio_mixer *self, const audio_mixer_track *track, const AVFrame *frame) {
    const int64_t timestamp = frame->pts != AV_NOPTS_VALUE ? frame->pts : frame->best_effort_timestamp;
    if (timestamp == AV_NOPTS_VALUE)
        return AV_NOPTS_VALUE;
    return av_rescale_q(timestamp, track->stream->time_base, AV_TIME_BASE_Q) - self->start_time_us;
}

static void append_samples(audio_mixer *self, audio_mixer_track *track, int64_t position_us, float *samples, int num_samples) {
    if (!self->origin_set) {
        self->origin_set = true;
        self->origin_us = position_us != AV_NOPTS_VALUE ? position_us : 0;
    }

    const int64_t end_position = self->mixed_samples + av_audio_fifo_size(track->fifo);
    const int64_t frame_position = position_us != AV_NOPTS_VALUE ? av_rescale(position_us - self->origin_us, self->sample_rate, AV_TIME_BASE) : end_position;
    const int64_t max_gap = (int64_t)(MAX_GAP_SECONDS_BEFORE_PADDING * self->sample_rate);
    if ((!track->started || frame_position - end_position > max_gap) && frame_position > end_position)
        write_silence(self, track, frame_position - end_position);

    if (!track->started && frame_position < end_position) {
        const int64_t skipped = FFMIN(end_position - frame_position, num_samples);
        samples += skipped * self->num_channels;
        num_samples -= (int)skipped;
    }

    track->started = true;
    if (num_samples > 0) {
        void *data = samples;
        av_audio_fifo_write(track->fifo, &data, num_samples);
    }
}

static void convert_and_append_frame(audio_mixer *self, audio_mixer_track *track, const AVFrame *frame) {
    if (!resampler_matches_frame(track, frame)
        && !open_track_resampler(track, &frame->ch_layout, frame->format, frame->sample_rate, self->sample_rate, self->num_channels))
        return;

    const int input_sample_rate = track->swr_input.sample_rate;
    const int max_samples = (int)av_rescale_rnd(swr_get_delay(track->swr, input_sample_rate) + frame->nb_samples,
                                                self->sample_rate, input_sample_rate, AV_ROUND_UP);
    if (max_samples <= 0 || !buffer_reserve(&self->converted, max_samples, self->num_channels))
        return;

    uint8_t *output = (uint8_t*)self->converted.data;
    const int num_samples = swr_convert(track->swr, &output, max_samples, (const uint8_t**)frame->extended_data, frame->nb_samples);
    if (num_samples > 0)
        append_samples(self, track, frame_position_us(self, track, frame), self->converted.data, num_samples);
}

static void receive_track_frames(audio_mixer *self, audio_mixer_track *track, int64_t discard_before_us) {
    while (avcodec_receive_frame(track->codec_ctx, self->frame) >= 0) {
        const int64_t position_us = frame_position_us(self, track, self->frame);
        if (position_us == AV_NOPTS_VALUE || position_us >= discard_before_us)
            convert_and_append_frame(self, track, self->frame);
        av_frame_unref(self->frame);
    }
}

void audio_mixer_decode(audio_mixer *self, int track_index, const AVPacket *packet, int64_t discard_before_us) {
    if (track_index < 0 || track_index >= self->num_tracks)
        return;

    audio_mixer_track *track = &self->tracks[track_index];
    const int result = avcodec_send_packet(track->codec_ctx, packet);
    if (result >= 0 || result == AVERROR(EAGAIN))
        receive_track_frames(self, track, discard_before_us);
}

void audio_mixer_drain(audio_mixer *self, int64_t discard_before_us) {
    for (int i = 0; i < self->num_tracks; ++i) {
        audio_mixer_track *track = &self->tracks[i];
        avcodec_send_packet(track->codec_ctx, NULL);
        receive_track_frames(self, track, discard_before_us);
        track->ended = true;
    }
}

static void pad_lagging_tracks(audio_mixer *self) {
    int max_size = 0;
    for (int i = 0; i < self->num_tracks; ++i) {
        max_size = FFMAX(max_size, av_audio_fifo_size(self->tracks[i].fifo));
    }

    const int max_lag = MAX_TRACK_LAG_SECONDS * self->sample_rate;
    for (int i = 0; i < self->num_tracks; ++i) {
        audio_mixer_track *track = &self->tracks[i];
        const int size = av_audio_fifo_size(track->fifo);
        if (!track->ended && size < max_size - max_lag)
            write_silence(self, track, max_size - max_lag - size);
    }
}

static int get_mixable_samples(const audio_mixer *self) {
    int available = INT_MAX;
    int max_size = 0;
    for (int i = 0; i < self->num_tracks; ++i) {
        const int size = av_audio_fifo_size(self->tracks[i].fifo);
        max_size = FFMAX(max_size, size);
        if (!self->tracks[i].ended)
            available = FFMIN(available, size);
    }
    return available == INT_MAX ? max_size : available;
}

static bool add_track_samples(audio_mixer *self, audio_mixer_track *track, int num_samples) {
    const int num_track_samples = FFMIN(num_samples, av_audio_fifo_size(track->fifo));
    void *data = self->track_samples.data;
    if (av_audio_fifo_read(track->fifo, &data, num_track_samples) < num_track_samples)
        return false;

    if (!atomic_load(&track->enabled))
        return true;

    const float gain = atomic_load(&track->gain);
    const int num_values = num_track_samples * self->num_channels;
    for (int i = 0; i < num_values; ++i) {
        self->mixed.data[i] += self->track_samples.data[i] * gain;
    }
    return true;
}

static bool reserve_mix_buffers(audio_mixer *self, int num_samples) {
    if (!buffer_reserve(&self->track_samples, num_samples, self->num_channels) || !buffer_reserve(&self->mixed, num_samples, self->num_channels))
        return false;

    if (num_samples > self->output_capacity_samples) {
        int16_t *output = realloc(self->output, (size_t)num_samples * self->num_channels * sizeof(int16_t));
        if (!output)
            return false;
        self->output = output;
        self->output_capacity_samples = num_samples;
    }
    return true;
}

int audio_mixer_mix(audio_mixer *self, int16_t **samples) {
    pad_lagging_tracks(self);
    const int num_samples = get_mixable_samples(self);
    if (num_samples <= 0 || !reserve_mix_buffers(self, num_samples))
        return 0;

    const int num_values = num_samples * self->num_channels;
    memset(self->mixed.data, 0, (size_t)num_values * sizeof(float));
    for (int i = 0; i < self->num_tracks; ++i) {
        if (!add_track_samples(self, &self->tracks[i], num_samples))
            return 0;
    }

    for (int i = 0; i < num_values; ++i) {
        const float value = fminf(fmaxf(self->mixed.data[i], -1.0f), 1.0f);
        self->output[i] = (int16_t)lrintf(value * 32767.0f);
    }

    self->mixed_samples += num_samples;
    *samples = self->output;
    return num_samples;
}

void audio_mixer_flush(audio_mixer *self) {
    for (int i = 0; i < self->num_tracks; ++i) {
        audio_mixer_track *track = &self->tracks[i];
        avcodec_flush_buffers(track->codec_ctx);
        swr_init(track->swr);
        av_audio_fifo_reset(track->fifo);
        track->started = false;
        track->ended = false;
    }
    self->origin_set = false;
    self->mixed_samples = 0;
}

bool audio_mixer_get_origin_seconds(const audio_mixer *self, double *origin_seconds) {
    *origin_seconds = (double)self->origin_us / 1e6;
    return self->origin_set;
}
