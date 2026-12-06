#include "cut_input.h"

#include <stdio.h>
#include <stdlib.h>

#define FRAME_TIME_TOLERANCE_US 1000

static bool is_attached_picture(const AVStream *stream) {
    return stream->disposition & AV_DISPOSITION_ATTACHED_PIC;
}

static int find_reference_stream(AVFormatContext *format_ctx) {
    const int video_stream_index = av_find_best_stream(format_ctx, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    if (video_stream_index >= 0 && !is_attached_picture(format_ctx->streams[video_stream_index]))
        return video_stream_index;
    return av_find_best_stream(format_ctx, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
}

static bool is_selectable_audio_stream(const cut_input *self, int stream_index) {
    const AVCodecParameters *codecpar = self->format_ctx->streams[stream_index]->codecpar;
    return stream_index != self->reference_stream_index && codecpar->codec_type == AVMEDIA_TYPE_AUDIO && codecpar->codec_id != AV_CODEC_ID_NONE;
}

static int count_selected_audio_streams(const cut_input *self, const audio_selection *audio) {
    int count = 0;
    for (int i = 0; i < self->num_streams; ++i) {
        count += is_selectable_audio_stream(self, i) && audio_selection_find(audio, i);
    }
    return count;
}

static stream_role get_audio_stream_role(const cut_input *self, const audio_selection *audio, int stream_index, bool merge) {
    const selected_audio_stream *selected = audio_selection_find(audio, stream_index);
    if (!selected)
        return STREAM_IGNORED;

    const bool changes_codec = audio->codec != AV_CODEC_ID_NONE && self->format_ctx->streams[stream_index]->codecpar->codec_id != audio->codec;
    return merge || changes_codec || selected->volume != 1.0 ? STREAM_TRANSCODED : STREAM_COPIED;
}

static bool select_streams(cut_input *self, const audio_selection *audio) {
    self->num_streams = (int)self->format_ctx->nb_streams;
    self->stream_roles = calloc((size_t)self->num_streams, sizeof(stream_role));
    if (!self->stream_roles)
        return false;

    const bool merge = audio->merge && count_selected_audio_streams(self, audio) > 1;
    for (int i = 0; i < self->num_streams; ++i) {
        if (i == self->reference_stream_index)
            self->stream_roles[i] = STREAM_COPIED;
        else if (is_selectable_audio_stream(self, i))
            self->stream_roles[i] = get_audio_stream_role(self, audio, i, merge);
        self->num_used_streams += self->stream_roles[i] != STREAM_IGNORED;
    }
    return true;
}

int64_t packet_decode_timestamp(const AVPacket *packet) {
    return packet->dts != AV_NOPTS_VALUE ? packet->dts : packet->pts;
}

bool cut_input_open(cut_input *self, const char *filepath, const audio_selection *audio, AVIOInterruptCB interrupt_callback) {
    self->format_ctx = avformat_alloc_context();
    if (!self->format_ctx)
        return false;

    self->format_ctx->interrupt_callback = interrupt_callback;
    if (avformat_open_input(&self->format_ctx, filepath, NULL, NULL) < 0) {
        fprintf(stderr, "gsr-video-editor: failed to open %s\n", filepath);
        return false;
    }

    if (avformat_find_stream_info(self->format_ctx, NULL) < 0) {
        fprintf(stderr, "gsr-video-editor: failed to find stream info in %s\n", filepath);
        return false;
    }

    self->reference_stream_index = find_reference_stream(self->format_ctx);
    if (self->reference_stream_index < 0) {
        fprintf(stderr, "gsr-video-editor: %s has no video or audio stream\n", filepath);
        return false;
    }

    self->start_time_us = self->format_ctx->start_time == AV_NOPTS_VALUE ? 0 : self->format_ctx->start_time;
    return select_streams(self, audio);
}

void cut_input_transcode_unsupported_audio(cut_input *self, const AVOutputFormat *output_format) {
    for (int i = 0; i < self->num_streams; ++i) {
        const enum AVCodecID codec_id = self->format_ctx->streams[i]->codecpar->codec_id;
        if (is_selectable_audio_stream(self, i) && self->stream_roles[i] == STREAM_COPIED && avformat_query_codec(output_format, codec_id, FF_COMPLIANCE_NORMAL) == 0)
            self->stream_roles[i] = STREAM_TRANSCODED;
    }
}

void cut_input_close(cut_input *self) {
    avformat_close_input(&self->format_ctx);
    free(self->stream_roles);
    self->stream_roles = NULL;
}

int64_t cut_input_duration_us(const cut_input *self) {
    return self->format_ctx->duration > 0 ? self->format_ctx->duration : -1;
}

const AVStream *cut_input_reference_stream(const cut_input *self) {
    return self->format_ctx->streams[self->reference_stream_index];
}

int64_t cut_input_frame_duration(const AVStream *stream) {
    if (stream->avg_frame_rate.num > 0 && stream->avg_frame_rate.den > 0)
        return FFMAX(1, av_rescale_q(1, av_inv_q(stream->avg_frame_rate), stream->time_base));
    return 1;
}

bool cut_input_seek(cut_input *self, int64_t reference_timestamp) {
    const int result = av_seek_frame(self->format_ctx, self->reference_stream_index, reference_timestamp, AVSEEK_FLAG_BACKWARD);
    if (result < 0) {
        fprintf(stderr, "gsr-video-editor: failed to seek, error: %s\n", av_err2str(result));
        return false;
    }
    return true;
}

static bool fill_missing_pts(AVPacket *packet) {
    if (packet->pts == AV_NOPTS_VALUE)
        packet->pts = packet->dts;
    return packet->pts != AV_NOPTS_VALUE;
}

void cut_input_set_reads_reference_only(cut_input *self, bool reference_only) {
    self->reads_reference_only = reference_only;
}

int cut_input_num_read_streams(const cut_input *self) {
    return self->reads_reference_only ? 1 : self->num_used_streams;
}

static bool is_used_packet(const cut_input *self, const AVPacket *packet) {
    if (self->reads_reference_only)
        return packet->stream_index == self->reference_stream_index;
    return packet->stream_index < self->num_streams && self->stream_roles[packet->stream_index] != STREAM_IGNORED;
}

read_result cut_input_read_packet(cut_input *self, AVPacket *packet) {
    for (;;) {
        const int result = av_read_frame(self->format_ctx, packet);
        if (result == AVERROR_EOF)
            return READ_END;

        if (result < 0) {
            fprintf(stderr, "gsr-video-editor: failed to read the input, error: %s\n", av_err2str(result));
            return READ_ERROR;
        }

        if (is_used_packet(self, packet) && fill_missing_pts(packet))
            return READ_PACKET;
        av_packet_unref(packet);
    }
}

static bool is_measured_stream(const cut_input *self, int stream_index) {
    return stream_index == self->reference_stream_index || self->stream_roles[stream_index] == STREAM_COPIED;
}

static void add_measured_packet(const cut_input *self, int stream_index, int64_t size, sections_measurement *measurement) {
    if (stream_index == self->reference_stream_index) {
        ++measurement->num_reference_frames;
        measurement->reference_bytes += size;
    } else {
        measurement->copied_audio_bytes += size;
    }
}

static bool index_has_every_frame(const AVStream *stream) {
    return stream->nb_frames > 0 && avformat_index_get_entries_count(stream) >= stream->nb_frames;
}

static bool measured_streams_are_indexed(const cut_input *self) {
    for (int i = 0; i < self->num_streams; ++i) {
        if (is_measured_stream(self, i) && !index_has_every_frame(self->format_ctx->streams[i]))
            return false;
    }
    return true;
}

static void measure_indexed_packets(const cut_input *self, int64_t start_us, int64_t end_us, sections_measurement *measurement) {
    for (int stream_index = 0; stream_index < self->num_streams; ++stream_index) {
        if (!is_measured_stream(self, stream_index))
            continue;

        AVStream *stream = self->format_ctx->streams[stream_index];
        const int num_entries = avformat_index_get_entries_count(stream);
        for (int i = 0; i < num_entries; ++i) {
            const AVIndexEntry *entry = avformat_index_get_entry(stream, i);
            const int64_t timestamp_us = av_rescale_q(entry->timestamp, stream->time_base, AV_TIME_BASE_Q);
            if (timestamp_us >= start_us && timestamp_us < end_us)
                add_measured_packet(self, stream_index, entry->size, measurement);
        }
    }
}

static int start_measuring_streams(const cut_input *self, bool *measured_to_end) {
    int num_streams_left = 0;
    for (int i = 0; i < self->num_streams; ++i) {
        measured_to_end[i] = !is_measured_stream(self, i);
        num_streams_left += !measured_to_end[i];
    }
    return num_streams_left;
}

static bool measure_read_packets(cut_input *self, int64_t start_us, int64_t end_us, AVPacket *packet, bool *measured_to_end, sections_measurement *measurement) {
    if (!cut_input_seek(self, av_rescale_q(start_us, AV_TIME_BASE_Q, cut_input_reference_stream(self)->time_base)))
        return false;

    int num_streams_left = start_measuring_streams(self, measured_to_end);
    while (num_streams_left > 0) {
        const read_result result = cut_input_read_packet(self, packet);
        if (result != READ_PACKET)
            return result == READ_END;

        const int stream_index = packet->stream_index;
        const AVRational time_base = self->format_ctx->streams[stream_index]->time_base;
        const int64_t pts_us = av_rescale_q(packet->pts, time_base, AV_TIME_BASE_Q);
        const int64_t dts_us = av_rescale_q(packet_decode_timestamp(packet), time_base, AV_TIME_BASE_Q);
        if (!measured_to_end[stream_index]) {
            if (pts_us >= start_us && pts_us < end_us)
                add_measured_packet(self, stream_index, packet->size, measurement);

            const bool reached_end = stream_index == self->reference_stream_index ? dts_us >= end_us : pts_us >= end_us;
            if (reached_end) {
                measured_to_end[stream_index] = true;
                --num_streams_left;
            }
        }

        av_packet_unref(packet);
        if (dts_us > end_us + MAX_INTERLEAVE_DISTANCE_US)
            return true;
    }
    return true;
}

bool cut_input_measure_sections(cut_input *self, const cut_sections *sections, AVPacket *packet, sections_measurement *measurement) {
    *measurement = (sections_measurement){0};
    bool *measured_to_end = calloc((size_t)self->num_streams, sizeof(bool));
    if (!measured_to_end)
        return false;

    const bool indexed = measured_streams_are_indexed(self);
    bool success = true;
    for (int i = 0; success && i < sections->count; ++i) {
        const int64_t start_us = self->start_time_us + sections->items[i].start_us;
        const int64_t end_us = self->start_time_us + sections->items[i].end_us;
        if (indexed)
            measure_indexed_packets(self, start_us, end_us, measurement);
        else
            success = measure_read_packets(self, start_us, end_us, packet, measured_to_end, measurement);
    }

    free(measured_to_end);
    return success;
}

static bool read_end_of_frame_at(cut_input *self, int64_t time_us, AVPacket *packet, int64_t *frame_end_us) {
    const AVStream *stream = cut_input_reference_stream(self);
    *frame_end_us = time_us;
    if (!cut_input_seek(self, av_rescale_q(time_us, AV_TIME_BASE_Q, stream->time_base)))
        return false;

    for (;;) {
        const read_result result = cut_input_read_packet(self, packet);
        if (result != READ_PACKET)
            return result == READ_END;

        bool done = false;
        if (packet->stream_index == self->reference_stream_index) {
            const int64_t pts_us = av_rescale_q(packet->pts, stream->time_base, AV_TIME_BASE_Q);
            const int64_t dts_us = packet->dts != AV_NOPTS_VALUE ? av_rescale_q(packet->dts, stream->time_base, AV_TIME_BASE_Q) : pts_us;
            if (llabs(pts_us - time_us) <= FRAME_TIME_TOLERANCE_US) {
                const int64_t duration = packet->duration > 0 ? packet->duration : cut_input_frame_duration(stream);
                *frame_end_us = pts_us + av_rescale_q(duration, stream->time_base, AV_TIME_BASE_Q);
                done = true;
            } else {
                done = dts_us > time_us + FRAME_TIME_TOLERANCE_US;
            }
        }

        av_packet_unref(packet);
        if (done)
            return true;
    }
}

bool cut_input_include_frames_at_section_ends(cut_input *self, cut_sections *sections, AVPacket *packet) {
    if (cut_input_reference_stream(self)->codecpar->codec_type != AVMEDIA_TYPE_VIDEO)
        return true;

    for (int i = 0; i < sections->count; ++i) {
        cut_section *section = &sections->items[i];
        int64_t frame_end_us = 0;
        if (!read_end_of_frame_at(self, self->start_time_us + section->end_us, packet, &frame_end_us))
            return false;

        section->end_us = FFMAX(section->end_us, frame_end_us - self->start_time_us);
        if (i + 1 < sections->count)
            section->end_us = FFMIN(section->end_us, sections->items[i + 1].start_us);
    }
    return true;
}
