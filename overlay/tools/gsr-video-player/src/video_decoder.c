#include "video_decoder.h"
#include "hw_decoder.h"

#include <libavutil/hwcontext_vaapi.h>
#include <libavutil/hwcontext_cuda.h>
#include <libavutil/pixdesc.h>

#include <stdio.h>
#include <string.h>

typedef bool (*create_hw_device_fn)(video_decoder *self, const gpu_device *gpu);

static enum AVPixelFormat select_hw_pixel_format(AVCodecContext *codec_ctx, const enum AVPixelFormat *pix_fmts) {
    video_decoder *self = codec_ctx->opaque;
    for (const enum AVPixelFormat *pix_fmt = pix_fmts; *pix_fmt != AV_PIX_FMT_NONE; pix_fmt++) {
        if (*pix_fmt == self->hw_pix_fmt)
            return *pix_fmt;
    }
    fprintf(stderr, "hardware pix fmt %s not offered by decoder\n", av_get_pix_fmt_name(self->hw_pix_fmt));
    self->hw_pix_fmt_unavailable = true;
    return AV_PIX_FMT_NONE;
}

static const char *backend_name(enum AVHWDeviceType hw_type) {
    switch (hw_type) {
    case AV_HWDEVICE_TYPE_VAAPI: return "VAAPI";
    case AV_HWDEVICE_TYPE_CUDA:  return "NVDEC";
    default:                     return "software";
    }
}

static bool create_vaapi_device(video_decoder *self, const gpu_device *gpu) {
    if (av_hwdevice_ctx_create(&self->hw_device_ctx, AV_HWDEVICE_TYPE_VAAPI, gpu->render_node_path, NULL, 0) < 0) {
        fprintf(stderr, "failed to create VAAPI hwdevice for %s\n", gpu->render_node_path);
        return false;
    }
    self->hw_type = AV_HWDEVICE_TYPE_VAAPI;
    self->hw_pix_fmt = AV_PIX_FMT_VAAPI;
    const AVHWDeviceContext *device_ctx = (const AVHWDeviceContext*)self->hw_device_ctx->data;
    const AVVAAPIDeviceContext *vaapi_ctx = device_ctx->hwctx;
    self->va_display = vaapi_ctx->display;
    return true;
}

static bool create_cuda_device(video_decoder *self, const gpu_device *gpu) {
    if (!gpu->is_pci)
        return false;

    if (!cuda_loader_init(&self->cuda)) {
        fprintf(stderr, "CUDA library unavailable\n");
        return false;
    }
    self->cuda_loaded = true;

    int ordinal = 0;
    if (!cuda_loader_find_device_ordinal(&self->cuda, gpu->pci, &ordinal)) {
        fprintf(stderr, "no CUDA device matches %s\n", gpu->render_node_path);
        return false;
    }

    char device_name[16];
    snprintf(device_name, sizeof(device_name), "%d", ordinal);
    if (av_hwdevice_ctx_create(&self->hw_device_ctx, AV_HWDEVICE_TYPE_CUDA, device_name, NULL, 0) < 0) {
        fprintf(stderr, "failed to create CUDA hwdevice\n");
        return false;
    }
    self->hw_type = AV_HWDEVICE_TYPE_CUDA;
    self->hw_pix_fmt = AV_PIX_FMT_CUDA;
    const AVHWDeviceContext *device_ctx = (const AVHWDeviceContext*)self->hw_device_ctx->data;
    const AVCUDADeviceContext *cuda_device_ctx = device_ctx->hwctx;
    self->cuda_ctx = cuda_device_ctx->cuda_ctx;
    return true;
}

static bool use_software_decoding(video_decoder *self, const gpu_device *gpu) {
    (void)self;
    (void)gpu;
    return true;
}

static AVCodecContext *open_codec(video_decoder *self, const AVStream *stream, bool hardware) {
    const AVCodecParameters *stream_params = stream->codecpar;
    const char *backend = hardware ? backend_name(self->hw_type) : "software";
    const AVCodec *codec = hardware
        ? find_hw_decoder(stream_params->codec_id, self->hw_type, self->hw_pix_fmt)
        : avcodec_find_decoder(stream_params->codec_id);
    if (!codec) {
        fprintf(stderr, "no %s decoder for codec '%s'\n", backend, avcodec_get_name(stream_params->codec_id));
        return NULL;
    }

    AVCodecContext *codec_ctx = avcodec_alloc_context3(codec);
    if (!codec_ctx)
        return NULL;

    if (avcodec_parameters_to_context(codec_ctx, stream_params) < 0) {
        avcodec_free_context(&codec_ctx);
        return NULL;
    }

    if (hardware) {
        codec_ctx->hw_device_ctx   = av_buffer_ref(self->hw_device_ctx);
        codec_ctx->opaque          = self;
        codec_ctx->get_format      = select_hw_pixel_format;
    } else {
        codec_ctx->thread_count  = 0;
    }
    codec_ctx->pkt_timebase = stream->time_base;

    if (avcodec_open2(codec_ctx, codec, NULL) < 0) {
        fprintf(stderr, "failed to open %s video decoder\n", backend);
        avcodec_free_context(&codec_ctx);
        return NULL;
    }
    return codec_ctx;
}

void video_decoder_close(video_decoder *self) {
    avcodec_free_context(&self->codec_ctx);
    av_buffer_unref(&self->hw_device_ctx);
    if (self->cuda_loaded)
        cuda_loader_deinit(&self->cuda);
    self->cuda_loaded = false;
    self->cuda_ctx = NULL;
    self->va_display = NULL;
    self->hw_type = AV_HWDEVICE_TYPE_NONE;
    self->hw_pix_fmt = AV_PIX_FMT_NONE;
}

static bool try_open(video_decoder *self, const AVStream *stream, const gpu_device *gpu, create_hw_device_fn create_hw_device) {
    if (create_hw_device(self, gpu))
        self->codec_ctx = open_codec(self, stream, self->hw_type != AV_HWDEVICE_TYPE_NONE);

    if (self->codec_ctx) {
        fprintf(stderr, "[player] using %s video decode\n", backend_name(self->hw_type));
        return true;
    }
    video_decoder_close(self);
    return false;
}

bool video_decoder_open(video_decoder *self, const AVStream *stream, const gpu_device *gpu) {
    memset(self, 0, sizeof(*self));
    video_decoder_close(self);
    return try_open(self, stream, gpu, create_cuda_device)
        || try_open(self, stream, gpu, create_vaapi_device)
        || try_open(self, stream, gpu, use_software_decoding);
}

bool video_decoder_is_hardware(const video_decoder *self) {
    return self->codec_ctx && self->codec_ctx->hw_device_ctx;
}

bool video_decoder_hw_pix_fmt_unavailable(const video_decoder *self) {
    return self->hw_pix_fmt_unavailable;
}

bool video_decoder_fall_back_to_software(video_decoder *self, const AVStream *stream) {
    AVCodecContext *codec_ctx = open_codec(self, stream, false);
    if (!codec_ctx)
        return false;

    avcodec_free_context(&self->codec_ctx);
    self->codec_ctx = codec_ctx;
    fprintf(stderr, "[player] using software video decode\n");
    return true;
}

cuda_loader *video_decoder_get_cuda_loader(video_decoder *self) {
    return self->cuda_loaded ? &self->cuda : NULL;
}
