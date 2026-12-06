#ifndef GSR_GPU_SCALER_H
#define GSR_GPU_SCALER_H

#include <libavfilter/avfilter.h>
#include <libavutil/frame.h>

#include <stdbool.h>

typedef struct {
    int width;
    int height;
    enum AVPixelFormat format;
    AVBufferRef *upload_device_ctx;
} gpu_scaler_target;

typedef struct {
    AVFilterGraph *graph;
    AVFilterContext *source;
    AVFilterContext *sink;
    AVFrame *scaled;
} gpu_scaler;

bool gpu_scaler_init(gpu_scaler *self, const AVFrame *first_frame, AVRational time_base, const gpu_scaler_target *target);
void gpu_scaler_deinit(gpu_scaler *self);
bool gpu_scaler_is_active(const gpu_scaler *self);
AVFrame *gpu_scaler_scale(gpu_scaler *self, AVFrame *frame);

#endif
