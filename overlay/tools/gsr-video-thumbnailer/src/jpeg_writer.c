#include "jpeg_writer.h"
#include "frame_convert.h"

#include <libavcodec/avcodec.h>

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#include <sys/stat.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

typedef int file_io_size;

static int close_file(int fd) {
    return _close(fd);
}

static int unlink_file(const char *filepath) {
    return _unlink(filepath);
}

#else

#include <unistd.h>

typedef ssize_t file_io_size;

static int close_file(int fd) {
    return close(fd);
}

static int unlink_file(const char *filepath) {
    return unlink(filepath);
}

#endif

#define JPEG_QSCALE 3

static bool encode_frame(AVCodecContext *codec_ctx, const AVCodec *codec, AVFrame *yuv_image, AVPacket *packet) {
    codec_ctx->width = yuv_image->width;
    codec_ctx->height = yuv_image->height;
    codec_ctx->pix_fmt = yuv_image->format;
    codec_ctx->color_range = AVCOL_RANGE_JPEG;
    codec_ctx->time_base = (AVRational){ 1, 1 };
    codec_ctx->flags |= AV_CODEC_FLAG_QSCALE;
    codec_ctx->global_quality = FF_QP2LAMBDA * JPEG_QSCALE;
    yuv_image->quality = codec_ctx->global_quality;

    return avcodec_open2(codec_ctx, codec, NULL) == 0
        && avcodec_send_frame(codec_ctx, yuv_image) == 0
        && avcodec_send_frame(codec_ctx, NULL) == 0
        && avcodec_receive_packet(codec_ctx, packet) == 0;
}

static AVPacket *encode_jpeg(AVFrame *yuv_image) {
    const AVCodec *codec = avcodec_find_encoder(AV_CODEC_ID_MJPEG);
    if (!codec) {
        fprintf(stderr, "gsr-video-thumbnailer: ffmpeg is missing the mjpeg encoder\n");
        return NULL;
    }

    AVCodecContext *codec_ctx = avcodec_alloc_context3(codec);
    AVPacket *packet = av_packet_alloc();
    if (!codec_ctx || !packet || !encode_frame(codec_ctx, codec, yuv_image, packet)) {
        fprintf(stderr, "gsr-video-thumbnailer: failed to encode jpeg\n");
        av_packet_free(&packet);
    }

    avcodec_free_context(&codec_ctx);
    return packet;
}

static bool write_all(int fd, const uint8_t *data, size_t size) {
    size_t written = 0;
    while (written < size) {
#ifdef _WIN32
        const file_io_size result = _write(fd, data + written, (unsigned int)(size - written));
#else
        const file_io_size result = write(fd, data + written, size - written);
#endif
        if (result < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        written += (size_t)result;
    }
    return true;
}

static bool write_file_atomically(const char *filepath, const uint8_t *data, size_t size) {
    char temp_filepath[PATH_MAX];
    if (snprintf(temp_filepath, sizeof(temp_filepath), "%s.XXXXXX", filepath) >= (int)sizeof(temp_filepath)) {
        fprintf(stderr, "gsr-video-thumbnailer: output filepath is too long: %s\n", filepath);
        return false;
    }

#ifdef _WIN32
    if (_mktemp_s(temp_filepath, strlen(temp_filepath) + 1) != 0) {
        fprintf(stderr, "gsr-video-thumbnailer: failed to create a temporary file for %s\n", filepath);
        return false;
    }
    const int fd = _open(temp_filepath, _O_CREAT | _O_EXCL | _O_WRONLY | _O_BINARY, _S_IREAD | _S_IWRITE);
#else
    const int fd = mkstemp(temp_filepath);
#endif
    if (fd == -1) {
        fprintf(stderr, "gsr-video-thumbnailer: failed to create %s, error: %s\n", temp_filepath, strerror(errno));
        return false;
    }

    const bool written = write_all(fd, data, size);
    const bool closed = close_file(fd) == 0;

#ifdef _WIN32
    const bool renamed = written && closed && MoveFileExA(temp_filepath, filepath, MOVEFILE_REPLACE_EXISTING) != 0;
#else
    const bool renamed = written && closed && rename(temp_filepath, filepath) == 0;
#endif
    if (!renamed) {
        fprintf(stderr, "gsr-video-thumbnailer: failed to write %s, error: %s\n", filepath, strerror(errno));
        unlink_file(temp_filepath);
        return false;
    }
    return true;
}

bool write_jpeg(const AVFrame *image, const char *filepath) {
    AVFrame *yuv_image = frame_alloc_image(AV_PIX_FMT_YUVJ420P, image->width, image->height);
    if (!yuv_image || !frame_convert(image, AVCOL_SPC_RGB, AVCOL_RANGE_JPEG, yuv_image)) {
        av_frame_free(&yuv_image);
        return false;
    }

    AVPacket *packet = encode_jpeg(yuv_image);
    av_frame_free(&yuv_image);
    if (!packet)
        return false;

    const bool written = write_file_atomically(filepath, packet->data, (size_t)packet->size);
    av_packet_free(&packet);
    return written;
}
