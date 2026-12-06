#ifndef GSR_AUDIO_TRANSCODER_H
#define GSR_AUDIO_TRANSCODER_H

#include "audio_selection.h"
#include "cut_input.h"
#include "cut_output.h"

#include <libavcodec/avcodec.h>
#include <libavfilter/avfilter.h>

#include <stdbool.h>
#include <stdint.h>

#define DEFAULT_AUDIO_BITRATE 128000

typedef struct {
    const AVStream *stream;
    AVCodecContext *decoder;
    AVFilterContext *source;
    double gain;
    int64_t next_sample;
} audio_transcoder_input;

typedef struct {
    audio_transcoder_input *inputs;
    int num_inputs;
    AVFilterGraph *graph;
    AVFilterContext *sink;
    AVCodecContext *encoder;
    AVDictionary *metadata;
    int output_stream_index;
} audio_transcoder;

typedef struct {
    audio_transcoder *items;
    int count;
    AVFrame *decoded;
    AVFrame *trimmed;
    AVFrame *filtered;
    AVPacket *encoded;
} audio_transcoders;

bool audio_transcoders_init(audio_transcoders *self, const cut_input *input, const audio_selection *selection, const AVOutputFormat *output_format);
void audio_transcoders_deinit(audio_transcoders *self);

audio_transcoder *audio_transcoders_find(audio_transcoders *self, int stream_index, int *input_index);
bool audio_transcoders_handle_packet(audio_transcoders *self, cut_output *output, const AVPacket *packet, const section_window *window);
bool audio_transcoders_end_section(audio_transcoders *self, cut_output *output, const section_window *window);
bool audio_transcoders_finish(audio_transcoders *self, cut_output *output);

#endif
