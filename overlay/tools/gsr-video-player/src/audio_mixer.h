#ifndef GSR_AUDIO_MIXER_H
#define GSR_AUDIO_MIXER_H

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libswresample/swresample.h>

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    AVChannelLayout layout;
    enum AVSampleFormat format;
    int sample_rate;
} audio_mixer_resampler_input;

typedef struct {
    const AVStream *stream;
    AVCodecContext *codec_ctx;
    SwrContext *swr;
    audio_mixer_resampler_input swr_input;
    AVAudioFifo *fifo;
    bool started;
    bool ended;
    atomic_bool enabled;
    _Atomic float gain;
} audio_mixer_track;

typedef struct {
    float *data;
    int capacity_samples;
} audio_mixer_buffer;

typedef struct {
    audio_mixer_track *tracks;
    int num_tracks;
    int sample_rate;
    int num_channels;
    int64_t start_time_us;
    bool origin_set;
    int64_t origin_us;
    int64_t mixed_samples;
    AVFrame *frame;
    audio_mixer_buffer converted;
    audio_mixer_buffer silence;
    audio_mixer_buffer track_samples;
    audio_mixer_buffer mixed;
    int16_t *output;
    int output_capacity_samples;
} audio_mixer;

bool audio_mixer_init(audio_mixer *self, const AVFormatContext *format_ctx, int64_t start_time_us, int sample_rate, int num_channels);
void audio_mixer_deinit(audio_mixer *self);

int audio_mixer_find_track(const audio_mixer *self, int stream_index);
void audio_mixer_set_track_enabled(audio_mixer *self, int track_index, bool enabled);
void audio_mixer_set_track_volume(audio_mixer *self, int track_index, float volume);
void audio_mixer_decode(audio_mixer *self, int track_index, const AVPacket *packet, int64_t discard_before_us);
void audio_mixer_drain(audio_mixer *self, int64_t discard_before_us);
int audio_mixer_mix(audio_mixer *self, int16_t **samples);
void audio_mixer_flush(audio_mixer *self);
bool audio_mixer_get_origin_seconds(const audio_mixer *self, double *origin_seconds);

#endif
