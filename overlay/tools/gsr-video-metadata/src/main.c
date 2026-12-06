#include <libavcodec/packet.h>
#include <libavformat/avformat.h>
#include <libavutil/log.h>

#include <stdint.h>
#include <stdio.h>

static int64_t get_streams_duration(const AVFormatContext *format_ctx) {
    int64_t start = INT64_MAX;
    int64_t end = INT64_MIN;
    for (unsigned int i = 0; i < format_ctx->nb_streams; ++i) {
        const AVStream *stream = format_ctx->streams[i];
        if (stream->duration == AV_NOPTS_VALUE || stream->duration <= 0 || (stream->disposition & AV_DISPOSITION_ATTACHED_PIC))
            continue;

        const int64_t stream_start = stream->start_time == AV_NOPTS_VALUE ? 0 : av_rescale_q(stream->start_time, stream->time_base, AV_TIME_BASE_Q);
        start = FFMIN(start, stream_start);
        end = FFMAX(end, stream_start + av_rescale_q(stream->duration, stream->time_base, AV_TIME_BASE_Q));
    }
    return end > start ? end - start : AV_NOPTS_VALUE;
}

static int64_t get_duration(AVFormatContext *format_ctx) {
    if (format_ctx->duration > 0)
        return format_ctx->duration;

    const int64_t streams_duration = get_streams_duration(format_ctx);
    if (streams_duration != AV_NOPTS_VALUE)
        return streams_duration;

    AVPacket *packet = av_packet_alloc();
    if (packet && av_read_frame(format_ctx, packet) >= 0)
        av_packet_unref(packet);
    av_packet_free(&packet);
    return format_ctx->duration > 0 ? format_ctx->duration : AV_NOPTS_VALUE;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <video-filepath>\n", argv[0]);
        fprintf(stderr, "  Prints the metadata of the video, one key=value per line.\n");
        return 1;
    }

    av_log_set_level(AV_LOG_ERROR);

    AVFormatContext *format_ctx = NULL;
    if (avformat_open_input(&format_ctx, argv[1], NULL, NULL) < 0) {
        fprintf(stderr, "gsr-video-metadata: failed to open %s\n", argv[1]);
        return 1;
    }

    const int64_t duration = get_duration(format_ctx);
    if (duration != AV_NOPTS_VALUE)
        printf("duration=%.3f\n", duration / (double)AV_TIME_BASE);

    avformat_close_input(&format_ctx);
    return 0;
}
