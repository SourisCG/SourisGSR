#include "audio_selection.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int count_streams(const char *audio_streams) {
    int count = 1;
    for (const char *c = audio_streams; *c != '\0'; ++c) {
        count += *c == ',';
    }
    return count;
}

static bool parse_stream(const char **str, selected_audio_stream *stream) {
    char *end = NULL;
    const long index = strtol(*str, &end, 10);
    if (end == *str || index < 0)
        return false;

    stream->stream_index = (int)index;
    stream->volume = 1.0;
    if (*end == ':') {
        const char *volume_start = end + 1;
        stream->volume = strtod(volume_start, &end);
        if (end == volume_start || !isfinite(stream->volume) || stream->volume < 0.0 || stream->volume > 1.0)
            return false;
    }

    if (*end != ',' && *end != '\0')
        return false;

    *str = *end == ',' ? end + 1 : end;
    return true;
}

bool audio_selection_parse(audio_selection *self, const char *audio_streams, bool merge, enum AVCodecID codec) {
    *self = (audio_selection){ .all_streams = audio_streams == NULL, .merge = merge, .codec = codec };
    if (!audio_streams || audio_streams[0] == '\0')
        return true;

    self->streams = calloc((size_t)count_streams(audio_streams), sizeof(selected_audio_stream));
    if (!self->streams)
        return false;

    for (const char *str = audio_streams; *str != '\0';) {
        if (!parse_stream(&str, &self->streams[self->num_streams])) {
            fprintf(stderr, "gsr-video-editor: invalid audio streams \"%s\", expected <stream-index>[:<volume>] separated by ','\n", audio_streams);
            audio_selection_free(self);
            return false;
        }
        ++self->num_streams;
    }
    return true;
}

void audio_selection_free(audio_selection *self) {
    free(self->streams);
    self->streams = NULL;
    self->num_streams = 0;
}

const selected_audio_stream *audio_selection_find(const audio_selection *self, int stream_index) {
    static const selected_audio_stream full_volume = { .volume = 1.0 };
    if (self->all_streams)
        return &full_volume;

    for (int i = 0; i < self->num_streams; ++i) {
        if (self->streams[i].stream_index == stream_index)
            return &self->streams[i];
    }
    return NULL;
}
