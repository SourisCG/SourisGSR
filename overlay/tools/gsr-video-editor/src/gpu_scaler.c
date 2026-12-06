#include "gpu_scaler.h"

#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavutil/pixdesc.h>

#include <stdio.h>

static AVFilterContext *create_source(AVFilterGraph *graph, const AVFrame *frame, AVRational time_base) {
    AVFilterContext *source = avfilter_graph_alloc_filter(graph, avfilter_get_by_name("buffer"), "source");
    AVBufferSrcParameters *params = av_buffersrc_parameters_alloc();
    if (!source || !params) {
        av_free(params);
        return NULL;
    }

    params->format = frame->format;
    params->width = frame->width;
    params->height = frame->height;
    params->time_base = time_base;
    params->sample_aspect_ratio = frame->sample_aspect_ratio.num > 0 ? frame->sample_aspect_ratio : (AVRational){ 1, 1 };
    params->hw_frames_ctx = frame->hw_frames_ctx;
    const bool initialized = av_buffersrc_parameters_set(source, params) >= 0 && avfilter_init_str(source, NULL) >= 0;
    av_free(params);
    return initialized ? source : NULL;
}

static AVFilterContext *create_upload(AVFilterGraph *graph, AVBufferRef *device_ctx) {
    AVFilterContext *upload = avfilter_graph_alloc_filter(graph, avfilter_get_by_name("hwupload"), "upload");
    if (!upload)
        return NULL;

    upload->hw_device_ctx = av_buffer_ref(device_ctx);
    return upload->hw_device_ctx && avfilter_init_str(upload, NULL) >= 0 ? upload : NULL;
}

static AVFilterContext *create_scale(AVFilterGraph *graph, const gpu_scaler_target *target) {
    const AVFilter *filter = avfilter_get_by_name("scale_vaapi");
    char args[128];
    snprintf(args, sizeof(args), "w=%d:h=%d:format=%s", target->width, target->height, av_get_pix_fmt_name(target->format));

    AVFilterContext *scale = NULL;
    if (!filter || avfilter_graph_create_filter(&scale, filter, "scale", args, NULL, graph) < 0)
        return NULL;

    return scale;
}

static bool link_filters(AVFilterContext *const *filters, int num_filters) {
    for (int i = 0; i + 1 < num_filters; ++i) {
        if (avfilter_link(filters[i], 0, filters[i + 1], 0) < 0)
            return false;
    }
    return true;
}

static bool create_graph(gpu_scaler *self, const AVFrame *first_frame, AVRational time_base, const gpu_scaler_target *target) {
    self->graph = avfilter_graph_alloc();
    if (!self->graph)
        return false;

    AVFilterContext *filters[4];
    int num_filters = 0;
    filters[num_filters++] = self->source = create_source(self->graph, first_frame, time_base);
    if (!first_frame->hw_frames_ctx)
        filters[num_filters++] = create_upload(self->graph, target->upload_device_ctx);
    filters[num_filters++] = create_scale(self->graph, target);
    avfilter_graph_create_filter(&self->sink, avfilter_get_by_name("buffersink"), "sink", NULL, NULL, self->graph);
    filters[num_filters++] = self->sink;

    for (int i = 0; i < num_filters; ++i) {
        if (!filters[i])
            return false;
    }
    return link_filters(filters, num_filters) && avfilter_graph_config(self->graph, NULL) >= 0;
}

bool gpu_scaler_init(gpu_scaler *self, const AVFrame *first_frame, AVRational time_base, const gpu_scaler_target *target) {
    *self = (gpu_scaler){0};
    self->scaled = av_frame_alloc();
    if (self->scaled && create_graph(self, first_frame, time_base, target))
        return true;

    gpu_scaler_deinit(self);
    return false;
}

void gpu_scaler_deinit(gpu_scaler *self) {
    avfilter_graph_free(&self->graph);
    av_frame_free(&self->scaled);
    *self = (gpu_scaler){0};
}

bool gpu_scaler_is_active(const gpu_scaler *self) {
    return self->graph != NULL;
}

AVFrame *gpu_scaler_scale(gpu_scaler *self, AVFrame *frame) {
    av_frame_unref(self->scaled);
    if (av_buffersrc_add_frame_flags(self->source, frame, AV_BUFFERSRC_FLAG_KEEP_REF) < 0 || av_buffersink_get_frame(self->sink, self->scaled) < 0)
        return NULL;
    return self->scaled;
}
