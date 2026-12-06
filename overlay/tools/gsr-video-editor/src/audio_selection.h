#ifndef GSR_AUDIO_SELECTION_H
#define GSR_AUDIO_SELECTION_H

#include <libavcodec/codec_id.h>

#include <stdbool.h>

typedef struct {
    int stream_index;
    double volume;
} selected_audio_stream;

typedef struct {
    bool all_streams;
    bool merge;
    enum AVCodecID codec;
    selected_audio_stream *streams;
    int num_streams;
} audio_selection;

bool audio_selection_parse(audio_selection *self, const char *audio_streams, bool merge, enum AVCodecID codec);
void audio_selection_free(audio_selection *self);
const selected_audio_stream *audio_selection_find(const audio_selection *self, int stream_index);

#endif
