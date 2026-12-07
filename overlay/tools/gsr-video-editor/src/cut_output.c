#include "cut_output.h"

#include <libavutil/opt.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <io.h>

static bool replace_file(const char *from, const char *to) {
    return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING) != 0;
}

static void delete_file(const char *path) {
    DeleteFileA(path);
}
#else
#include <sys/stat.h>
#include <unistd.h>

static bool replace_file(const char *from, const char *to) {
    return rename(from, to) == 0;
}

static void delete_file(const char *path) {
    unlink(path);
}
#endif

static unsigned int output_codec_tag(const AVOutputFormat *format, const AVCodecParameters *codecpar) {
    unsigned int supported_codec_tag = 0;
    const bool keep_codec_tag = !format->codec_tag
        || av_codec_get_id(format->codec_tag, codecpar->codec_tag) == codecpar->codec_id
        || !av_codec_get_tag2(format->codec_tag, codecpar->codec_id, &supported_codec_tag);
    return keep_codec_tag ? codecpar->codec_tag : 0;
}

static bool copy_stream_metadata(AVDictionary **output_metadata, const AVDictionary *input_metadata) {
    if (av_dict_copy(output_metadata, input_metadata, 0) < 0)
        return false;

    const AVDictionaryEntry *name = av_dict_get(input_metadata, "name", NULL, 0);
    if (name && !av_dict_get(input_metadata, "title", NULL, 0))
        return av_dict_set(output_metadata, "title", name->value, 0) >= 0;
    return true;
}

bool cut_output_add_copied_stream(cut_output *self, const AVStream *input_stream) {
    AVStream *output_stream = avformat_new_stream(self->format_ctx, NULL);
    if (!output_stream || avcodec_parameters_copy(output_stream->codecpar, input_stream->codecpar) < 0)
        return false;

    self->stream_map[input_stream->index] = output_stream->index;
    output_stream->codecpar->codec_tag = output_codec_tag(self->format_ctx->oformat, input_stream->codecpar);
    output_stream->time_base = input_stream->time_base;
    output_stream->sample_aspect_ratio = input_stream->sample_aspect_ratio;
    output_stream->disposition = input_stream->disposition;
    return copy_stream_metadata(&output_stream->metadata, input_stream->metadata);
}

int cut_output_add_encoded_stream(cut_output *self, const AVCodecContext *encoder, const AVDictionary *metadata) {
    AVStream *output_stream = avformat_new_stream(self->format_ctx, NULL);
    if (!output_stream || avcodec_parameters_from_context(output_stream->codecpar, encoder) < 0)
        return -1;

    output_stream->time_base = encoder->time_base;
    return copy_stream_metadata(&output_stream->metadata, metadata) ? output_stream->index : -1;
}

static bool copy_stream_side_data(AVStream *output_stream, const AVStream *input_stream, enum AVPacketSideDataType type) {
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(60, 31, 102)
    const AVCodecParameters *input = input_stream->codecpar;
    const AVPacketSideData *side_data = av_packet_side_data_get(input->coded_side_data, input->nb_coded_side_data, type);
    if (!side_data)
        return true;

    AVCodecParameters *output = output_stream->codecpar;
    AVPacketSideData *copy = av_packet_side_data_new(&output->coded_side_data, &output->nb_coded_side_data, type, side_data->size, 0);
    if (!copy)
        return false;
    memcpy(copy->data, side_data->data, side_data->size);
    return true;
#else
    size_t size = 0;
    const uint8_t *data = av_stream_get_side_data(input_stream, type, &size);
    if (!data)
        return true;

    uint8_t *copy = av_stream_new_side_data(output_stream, type, size);
    if (!copy)
        return false;
    memcpy(copy, data, size);
    return true;
#endif
}

bool cut_output_copy_display_matrix(cut_output *self, int output_stream_index, const AVStream *input_stream) {
    return copy_stream_side_data(self->format_ctx->streams[output_stream_index], input_stream, AV_PKT_DATA_DISPLAYMATRIX);
}

bool cut_output_copy_hdr_metadata(cut_output *self, int output_stream_index, const AVStream *input_stream) {
    AVStream *output_stream = self->format_ctx->streams[output_stream_index];
    return copy_stream_side_data(output_stream, input_stream, AV_PKT_DATA_MASTERING_DISPLAY_METADATA)
        && copy_stream_side_data(output_stream, input_stream, AV_PKT_DATA_CONTENT_LIGHT_LEVEL);
}

static bool create_temp_file(cut_output *self, const char *filepath) {
#ifdef _WIN32
    if (snprintf(self->temp_filepath, sizeof(self->temp_filepath), "%s.tmp", filepath) >= (int)sizeof(self->temp_filepath)) {
        self->temp_filepath[0] = '\0';
        fprintf(stderr, "gsr-video-editor: output filepath is too long: %s\n", filepath);
        return false;
    }

    DeleteFileA(self->temp_filepath);
    const HANDLE file = CreateFileA(self->temp_filepath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "gsr-video-editor: failed to create %s, error: %lu\n", self->temp_filepath, (unsigned long)GetLastError());
        self->temp_filepath[0] = '\0';
        return false;
    }
    CloseHandle(file);
    return true;
#else
    if (snprintf(self->temp_filepath, sizeof(self->temp_filepath), "%s.XXXXXX", filepath) >= (int)sizeof(self->temp_filepath)) {
        self->temp_filepath[0] = '\0';
        fprintf(stderr, "gsr-video-editor: output filepath is too long: %s\n", filepath);
        return false;
    }

    const int fd = mkstemp(self->temp_filepath);
    if (fd == -1) {
        fprintf(stderr, "gsr-video-editor: failed to create %s, error: %s\n", self->temp_filepath, strerror(errno));
        self->temp_filepath[0] = '\0';
        return false;
    }

    const mode_t file_creation_mask = umask(0);
    umask(file_creation_mask);
    fchmod(fd, 0666 & ~file_creation_mask);
    close(fd);
    return true;
#endif
}

bool cut_output_create(cut_output *self, const char *filepath, const cut_input *input) {
    const AVOutputFormat *format = av_guess_format(NULL, filepath, NULL);
    if (!format || (format->flags & AVFMT_NOFILE)) {
        fprintf(stderr, "gsr-video-editor: unsupported output format for %s\n", filepath);
        return false;
    }

    self->stream_map = malloc((size_t)input->num_streams * sizeof(int));
    if (!self->stream_map || avformat_alloc_output_context2(&self->format_ctx, format, NULL, NULL) < 0)
        return false;

    for (int i = 0; i < input->num_streams; ++i) {
        self->stream_map[i] = -1;
    }
    self->format_ctx->interrupt_callback = input->format_ctx->interrupt_callback;
    return av_dict_copy(&self->format_ctx->metadata, input->format_ctx->metadata, 0) >= 0;
}

bool cut_output_write_header(cut_output *self, const char *filepath) {
    if (!create_temp_file(self, filepath))
        return false;

    if (avio_open2(&self->format_ctx->pb, self->temp_filepath, AVIO_FLAG_WRITE, &self->format_ctx->interrupt_callback, NULL) < 0) {
        fprintf(stderr, "gsr-video-editor: failed to open %s for writing\n", self->temp_filepath);
        return false;
    }

    AVDictionary *options = NULL;
    if (av_opt_find(self->format_ctx->priv_data, "movflags", NULL, 0, 0))
        av_dict_set(&options, "movflags", "+use_metadata_tags", 0);

    const int result = avformat_write_header(self->format_ctx, &options);
    av_dict_free(&options);
    if (result < 0) {
        fprintf(stderr, "gsr-video-editor: failed to write the output header, error: %s\n", av_err2str(result));
        return false;
    }
    return true;
}

static int64_t stream_timestamp_shift(const timestamp_shift *shift, AVRational time_base) {
    return av_rescale_q_rnd(shift->output_offset_us, AV_TIME_BASE_Q, time_base, AV_ROUND_UP)
        - av_rescale_q_rnd(shift->origin, shift->origin_time_base, time_base, AV_ROUND_DOWN);
}

int64_t timestamp_shift_apply_us(const timestamp_shift *shift, int64_t input_us) {
    return input_us - av_rescale_q(shift->origin, shift->origin_time_base, AV_TIME_BASE_Q) + shift->output_offset_us;
}

static bool write_packet(cut_output *self, AVPacket *packet) {
    const int result = av_interleaved_write_frame(self->format_ctx, packet);
    if (result < 0) {
        fprintf(stderr, "gsr-video-editor: failed to write a packet, error: %s\n", av_err2str(result));
        return false;
    }
    return true;
}

static int64_t get_output_size(const cut_output *self) {
    return self->format_ctx && self->format_ctx->pb ? avio_tell(self->format_ctx->pb) : 0;
}

static void update_end(cut_output *self, int64_t end_us) {
    self->end_us = FFMAX(self->end_us, end_us);
    progress_reporter_update(&self->progress, self->end_us, get_output_size(self));
}

bool cut_output_write_encoded_packet(cut_output *self, AVPacket *packet, AVRational time_base) {
    const int64_t packet_end = packet->pts + FFMAX(packet->duration, 1);
    update_end(self, av_rescale_q_rnd(packet_end, time_base, AV_TIME_BASE_Q, AV_ROUND_UP));

    av_packet_rescale_ts(packet, time_base, self->format_ctx->streams[packet->stream_index]->time_base);
    packet->pos = -1;
    return write_packet(self, packet);
}

void cut_output_extend_end(cut_output *self, int64_t end_us) {
    update_end(self, end_us);
}

bool cut_output_write_packet(cut_output *self, AVPacket *packet, const AVStream *input_stream, const timestamp_shift *shift) {
    const int64_t timestamp_offset = stream_timestamp_shift(shift, input_stream->time_base);
    packet->pts += timestamp_offset;
    packet->dts += timestamp_offset;

    const int64_t packet_end = packet->pts + FFMAX(packet->duration, 1);
    update_end(self, av_rescale_q_rnd(packet_end, input_stream->time_base, AV_TIME_BASE_Q, AV_ROUND_UP));

    AVStream *output_stream = self->format_ctx->streams[self->stream_map[packet->stream_index]];
    av_packet_rescale_ts(packet, input_stream->time_base, output_stream->time_base);
    packet->stream_index = output_stream->index;
    packet->pos = -1;
    return write_packet(self, packet);
}

bool cut_output_finish(cut_output *self, const char *filepath) {
    const int trailer_result = av_write_trailer(self->format_ctx);
    const int close_result = avio_closep(&self->format_ctx->pb);
    if (trailer_result < 0 || close_result < 0) {
        fprintf(stderr, "gsr-video-editor: failed to finish writing %s\n", self->temp_filepath);
        return false;
    }

    if (!replace_file(self->temp_filepath, filepath)) {
#ifdef _WIN32
        fprintf(stderr, "gsr-video-editor: failed to rename %s to %s, error: %lu\n", self->temp_filepath, filepath, (unsigned long)GetLastError());
#else
        fprintf(stderr, "gsr-video-editor: failed to rename %s to %s, error: %s\n", self->temp_filepath, filepath, strerror(errno));
#endif
        return false;
    }

    self->finished = true;
    return true;
}

void cut_output_close(cut_output *self) {
    if (self->format_ctx) {
        avio_closep(&self->format_ctx->pb);
        avformat_free_context(self->format_ctx);
        self->format_ctx = NULL;
    }

    if (!self->finished && self->temp_filepath[0] != '\0')
        delete_file(self->temp_filepath);

    free(self->stream_map);
    self->stream_map = NULL;
}
