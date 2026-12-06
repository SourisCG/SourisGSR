#include "thumbnail_frame.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>

#include <stdbool.h>
#include <stdio.h>

#define THUMBNAIL_POSITION_FRACTION 0.5

typedef struct {
    AVFormatContext *format_ctx;
    AVCodecContext *codec_ctx;
    int stream_index;
} video_input;

static bool open_decoder(video_input *self, const AVCodec *codec) {
    self->codec_ctx = avcodec_alloc_context3(codec);
    if (!self->codec_ctx)
        return false;

    if (avcodec_parameters_to_context(self->codec_ctx, self->format_ctx->streams[self->stream_index]->codecpar) < 0)
        return false;

    self->codec_ctx->thread_count = 0;
    self->codec_ctx->thread_type = FF_THREAD_SLICE;
    return avcodec_open2(self->codec_ctx, codec, NULL) == 0;
}

static bool video_input_open(video_input *self, const char *filepath) {
    if (avformat_open_input(&self->format_ctx, filepath, NULL, NULL) < 0) {
        fprintf(stderr, "gsr-video-thumbnailer: failed to open %s\n", filepath);
        return false;
    }

    if (avformat_find_stream_info(self->format_ctx, NULL) < 0) {
        fprintf(stderr, "gsr-video-thumbnailer: failed to find stream info in %s\n", filepath);
        return false;
    }

    const AVCodec *codec = NULL;
    self->stream_index = av_find_best_stream(self->format_ctx, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
    if (self->stream_index < 0) {
        fprintf(stderr, "gsr-video-thumbnailer: %s has no decodable video stream\n", filepath);
        return false;
    }

    if (!open_decoder(self, codec)) {
        fprintf(stderr, "gsr-video-thumbnailer: failed to open the video decoder for %s\n", filepath);
        return false;
    }
    return true;
}

static void video_input_close(video_input *self) {
    avcodec_free_context(&self->codec_ctx);
    avformat_close_input(&self->format_ctx);
}

static bool seek(video_input *self, int64_t timestamp) {
    if (av_seek_frame(self->format_ctx, -1, timestamp, AVSEEK_FLAG_BACKWARD) < 0)
        return false;

    avcodec_flush_buffers(self->codec_ctx);
    return true;
}

static bool decode_next_frame(video_input *self, AVPacket *packet, AVFrame *frame, bool start_at_keyframe) {
    bool sending_packets = !start_at_keyframe;
    for (;;) {
        const int receive_result = avcodec_receive_frame(self->codec_ctx, frame);
        if (receive_result == 0)
            return true;
        if (receive_result != AVERROR(EAGAIN))
            return false;

        if (av_read_frame(self->format_ctx, packet) < 0) {
            avcodec_send_packet(self->codec_ctx, NULL);
            continue;
        }

        if (packet->stream_index == self->stream_index) {
            sending_packets = sending_packets || (packet->flags & AV_PKT_FLAG_KEY);
            if (sending_packets)
                avcodec_send_packet(self->codec_ctx, packet);
        }
        av_packet_unref(packet);
    }
}

static bool seek_to_thumbnail_position(video_input *self) {
    const AVFormatContext *format_ctx = self->format_ctx;
    if (format_ctx->duration <= 0)
        return false;

    const int64_t start_time = format_ctx->start_time == AV_NOPTS_VALUE ? 0 : format_ctx->start_time;
    return seek(self, start_time + (int64_t)(format_ctx->duration * THUMBNAIL_POSITION_FRACTION));
}

static bool video_input_reopen(video_input *self, const char *filepath) {
    video_input_close(self);
    *self = (video_input){0};
    return video_input_open(self, filepath);
}

static bool decode_frame(video_input *input, const char *video_filepath, AVPacket *packet, AVFrame *frame) {
    if (seek_to_thumbnail_position(input) && decode_next_frame(input, packet, frame, true))
        return true;
    return video_input_reopen(input, video_filepath) && decode_next_frame(input, packet, frame, false);
}

AVFrame *decode_thumbnail_frame(const char *video_filepath) {
    video_input input = {0};
    AVPacket *packet = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();

    if (!packet || !frame || !video_input_open(&input, video_filepath)) {
        av_frame_free(&frame);
    } else if (!decode_frame(&input, video_filepath, packet, frame)) {
        fprintf(stderr, "gsr-video-thumbnailer: failed to decode a frame from %s\n", video_filepath);
        av_frame_free(&frame);
    }

    av_packet_free(&packet);
    video_input_close(&input);
    return frame;
}
