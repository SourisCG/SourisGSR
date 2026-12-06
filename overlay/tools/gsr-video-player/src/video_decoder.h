#ifndef GSR_VIDEO_DECODER_H
#define GSR_VIDEO_DECODER_H

#include "cuda_loader.h"
#include "gpu_device.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>

#include <stdbool.h>

typedef struct {
    AVCodecContext *codec_ctx;
    AVBufferRef *hw_device_ctx;
    enum AVHWDeviceType hw_type;
    enum AVPixelFormat hw_pix_fmt;
    bool hw_pix_fmt_unavailable;
    void *va_display;
    cuda_loader cuda;
    bool cuda_loaded;
    CUcontext cuda_ctx;
} video_decoder;

bool video_decoder_open(video_decoder *self, const AVStream *stream, const gpu_device *gpu);
void video_decoder_close(video_decoder *self);
bool video_decoder_is_hardware(const video_decoder *self);
bool video_decoder_hw_pix_fmt_unavailable(const video_decoder *self);
bool video_decoder_fall_back_to_software(video_decoder *self, const AVStream *stream);
cuda_loader *video_decoder_get_cuda_loader(video_decoder *self);

#endif
