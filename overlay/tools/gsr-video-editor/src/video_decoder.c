#include "video_decoder.h"
#include "hardware.h"
#include "hw_decoder.h"

#include <stdint.h>
#include <stdio.h>

static enum AVPixelFormat select_hardware_pixel_format(AVCodecContext *codec_ctx, const enum AVPixelFormat *formats) {
    const enum AVPixelFormat wanted = (enum AVPixelFormat)(intptr_t)codec_ctx->opaque;
    for (const enum AVPixelFormat *format = formats; *format != AV_PIX_FMT_NONE; ++format) {
        if (*format == wanted)
            return *format;
    }
    return avcodec_default_get_format(codec_ctx, formats);
}

static AVCodecContext *open_codec(const AVCodec *codec, const AVStream *stream, AVBufferRef *device_ctx, AVDictionary **options) {
    AVCodecContext *codec_ctx = avcodec_alloc_context3(codec);
    if (!codec_ctx || avcodec_parameters_to_context(codec_ctx, stream->codecpar) < 0) {
        avcodec_free_context(&codec_ctx);
        return NULL;
    }

    codec_ctx->pkt_timebase = stream->time_base;
    if (device_ctx) {
        codec_ctx->hw_device_ctx = av_buffer_ref(device_ctx);
        codec_ctx->opaque = (void*)(intptr_t)hardware_pixel_format(hardware_device_type(device_ctx));
        codec_ctx->get_format = select_hardware_pixel_format;
    } else {
        codec_ctx->thread_count = 0;
    }

    if (avcodec_open2(codec_ctx, codec, options) < 0)
        avcodec_free_context(&codec_ctx);
    return codec_ctx;
}

AVCodecContext *video_decoder_open(const AVStream *stream, AVBufferRef *device_ctx) {
    const enum AVCodecID codec_id = stream->codecpar->codec_id;
    const AVCodec *codec = device_ctx ? find_hw_decoder(codec_id, hardware_device_type(device_ctx), AV_PIX_FMT_NONE) : avcodec_find_decoder(codec_id);
    return codec ? open_codec(codec, stream, device_ctx, NULL) : NULL;
}

AVCodecContext *video_decoder_open_cuvid_resized(const AVStream *stream, AVBufferRef *cuda_device_ctx, int width, int height) {
    char name[64];
    snprintf(name, sizeof(name), "%s_cuvid", avcodec_get_name(stream->codecpar->codec_id));
    const AVCodec *codec = avcodec_find_decoder_by_name(name);
    if (!codec)
        return NULL;

    char resize[64];
    snprintf(resize, sizeof(resize), "%dx%d", width, height);
    AVDictionary *options = NULL;
    av_dict_set(&options, "resize", resize, 0);
    AVCodecContext *codec_ctx = open_codec(codec, stream, cuda_device_ctx, &options);
    av_dict_free(&options);
    return codec_ctx;
}
