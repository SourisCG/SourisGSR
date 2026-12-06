#include "media_size.h"

#include <libavformat/avformat.h>

#include <math.h>

static int find_reference_stream(AVFormatContext *format_ctx) {
    const int video_stream_index = av_find_best_stream(format_ctx, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    if (video_stream_index >= 0 && !(format_ctx->streams[video_stream_index]->disposition & AV_DISPOSITION_ATTACHED_PIC))
        return video_stream_index;
    return av_find_best_stream(format_ctx, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
}

bool media_size_open(media_size *self, const char *filepath) {
    *self = (media_size){ .stream_index = -1 };
    if (avformat_open_input(&self->format_ctx, filepath, NULL, NULL) < 0)
        return false;

    self->stream_index = find_reference_stream(self->format_ctx);
    self->file_size = self->format_ctx->pb ? avio_size(self->format_ctx->pb) : -1;
    self->start_time_us = self->format_ctx->start_time != AV_NOPTS_VALUE ? self->format_ctx->start_time : 0;
    self->duration_us = self->format_ctx->duration != AV_NOPTS_VALUE ? self->format_ctx->duration : 0;
    if (self->stream_index < 0 || self->file_size <= 0) {
        media_size_close(self);
        return false;
    }

    /* Matroska only reads its index (cues) on the first seek */
    av_seek_frame(self->format_ctx, self->stream_index, 0, AVSEEK_FLAG_BACKWARD);
    return true;
}

void media_size_close(media_size *self) {
    avformat_close_input(&self->format_ctx);
}

static int64_t to_stream_timestamp(const media_size *self, const AVStream *stream, double seconds) {
    return av_rescale_q(llround(seconds * AV_TIME_BASE) + self->start_time_us, AV_TIME_BASE_Q, stream->time_base);
}

static bool get_position_at(const media_size *self, AVStream *stream, double seconds, int64_t *position) {
    const int64_t timestamp = to_stream_timestamp(self, stream, seconds);
    const AVIndexEntry *before = avformat_index_get_entry_from_timestamp(stream, timestamp, AVSEEK_FLAG_BACKWARD | AVSEEK_FLAG_ANY);
    const AVIndexEntry *after = avformat_index_get_entry_from_timestamp(stream, timestamp, AVSEEK_FLAG_ANY);
    if (!before || before->pos < 0) {
        *position = after ? after->pos : -1;
        return *position >= 0;
    }

    const int64_t after_timestamp = after ? after->timestamp : to_stream_timestamp(self, stream, (double)self->duration_us / AV_TIME_BASE);
    const int64_t after_position = after ? after->pos : self->file_size;
    if (after_position < before->pos || after_timestamp <= before->timestamp) {
        *position = before->pos;
        return true;
    }

    const double fraction = (double)(timestamp - before->timestamp) / (double)(after_timestamp - before->timestamp);
    *position = before->pos + llround(fmin(fmax(fraction, 0.0), 1.0) * (double)(after_position - before->pos));
    return true;
}

static bool indexed_size_of_range(const media_size *self, const player_range *range, int64_t *size) {
    AVStream *stream = self->format_ctx->streams[self->stream_index];
    int64_t start_position = 0;
    int64_t end_position = 0;
    if (!get_position_at(self, stream, range->start_seconds, &start_position) || !get_position_at(self, stream, range->end_seconds, &end_position))
        return false;

    *size = FFMAX(0, end_position - start_position);
    return true;
}

static int64_t proportional_size_of_range(const media_size *self, const player_range *range) {
    if (self->duration_us <= 0)
        return -1;
    const double fraction = (range->end_seconds - range->start_seconds) * AV_TIME_BASE / (double)self->duration_us;
    return llround(fmin(fmax(fraction, 0.0), 1.0) * (double)self->file_size);
}

static player_range clamp_range_to_duration(const media_size *self, const player_range *range) {
    if (self->duration_us <= 0)
        return *range;
    const double duration_seconds = (double)self->duration_us / AV_TIME_BASE;
    return (player_range){ fmin(range->start_seconds, duration_seconds), fmin(range->end_seconds, duration_seconds) };
}

int64_t media_size_of_ranges(const media_size *self, const player_range *ranges, int num_ranges) {
    int64_t total_size = 0;
    for (int i = 0; i < num_ranges; ++i) {
        const player_range range = clamp_range_to_duration(self, &ranges[i]);
        if (range.end_seconds <= range.start_seconds)
            continue;

        int64_t size = 0;
        if (!indexed_size_of_range(self, &range, &size))
            size = proportional_size_of_range(self, &range);
        if (size < 0)
            return -1;
        total_size += size;
    }
    return FFMIN(total_size, self->file_size);
}
