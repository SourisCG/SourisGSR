#include "frame_converter.h"

#include <libavutil/hwcontext.h>
#include <libswscale/swscale.h>

#include <stdio.h>

void frame_converter_init(frame_converter *self, const frame_converter_target *target) {
    *self = (frame_converter){ .target = *target };
}

void frame_converter_deinit(frame_converter *self) {
    sws_freeContext(self->scalers.to_output);
    sws_freeContext(self->scalers.to_rgb);
    sws_freeContext(self->scalers.rgb_to_output);
    av_frame_free(&self->frames.downloaded);
    av_frame_free(&self->frames.rgb);
    av_frame_free(&self->frames.converted);
    if (self->tonemapper_initialized)
        tonemapper_deinit(&self->tonemapper);
    *self = (frame_converter){0};
}

static AVFrame *get_frame(AVFrame **frame) {
    if (!*frame)
        *frame = av_frame_alloc();
    if (*frame)
        av_frame_unref(*frame);
    return *frame;
}

static AVFrame *download_frame(frame_converter *self, AVFrame *frame) {
    if (!frame->hw_frames_ctx)
        return frame;

    AVFrame *downloaded = get_frame(&self->frames.downloaded);
    if (!downloaded || av_hwframe_transfer_data(downloaded, frame, 0) < 0 || av_frame_copy_props(downloaded, frame) < 0)
        return NULL;
    return downloaded;
}

static int get_sws_colorspace(enum AVColorSpace colorspace) {
    switch (colorspace) {
    case AVCOL_SPC_BT709:      return SWS_CS_ITU709;
    case AVCOL_SPC_SMPTE170M:
    case AVCOL_SPC_BT470BG:    return SWS_CS_ITU601;
    default:                   return SWS_CS_BT2020;
    }
}

typedef struct {
    int width;
    int height;
    enum AVPixelFormat format;
    int colorspace;
    bool full_range;
} scale_format;

static bool scale_frame(struct SwsContext **sws, const AVFrame *source, const scale_format *source_format, AVFrame *output, const scale_format *output_format) {
    struct SwsContext *previous_sws = *sws;
    *sws = sws_getCachedContext(*sws, source->width, source->height, source->format,
                                output_format->width, output_format->height, output_format->format, SWS_BICUBIC, NULL, NULL, NULL);
    if (!*sws)
        return false;

    if (*sws != previous_sws) {
        sws_setColorspaceDetails(*sws, sws_getCoefficients(source_format->colorspace), source_format->full_range,
                                 sws_getCoefficients(output_format->colorspace), output_format->full_range, 0, 1 << 16, 1 << 16);
    }

    output->format = output_format->format;
    output->width = output_format->width;
    output->height = output_format->height;
    if (av_frame_get_buffer(output, 0) < 0 || av_frame_copy_props(output, source) < 0)
        return false;

    return sws_scale(*sws, (const uint8_t *const*)source->data, source->linesize, 0, source->height, output->data, output->linesize) >= 0;
}

static scale_format get_source_format(const AVFrame *frame) {
    return (scale_format){
        .width = frame->width,
        .height = frame->height,
        .format = frame->format,
        .colorspace = get_sws_colorspace(frame->colorspace),
        .full_range = frame->color_range == AVCOL_RANGE_JPEG,
    };
}

static scale_format get_output_format(const frame_converter_target *target, int colorspace) {
    return (scale_format){
        .width = target->width,
        .height = target->height,
        .format = target->format,
        .colorspace = colorspace,
        .full_range = target->color_range == AVCOL_RANGE_JPEG,
    };
}

static void set_sdr_color_properties(AVFrame *frame, enum AVColorRange color_range) {
    frame->color_primaries = AVCOL_PRI_BT709;
    frame->color_trc = AVCOL_TRC_BT709;
    frame->colorspace = AVCOL_SPC_BT709;
    frame->color_range = color_range;
    av_frame_remove_side_data(frame, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
    av_frame_remove_side_data(frame, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
}

static AVFrame *convert_with_tonemapping(frame_converter *self, AVFrame *frame) {
    if (!self->tonemapper_initialized) {
        if (!tonemapper_init(&self->tonemapper, frame))
            return NULL;
        self->tonemapper_initialized = true;
    }

    const scale_format source_format = get_source_format(frame);
    const scale_format rgb_format = { self->target.width, self->target.height, AV_PIX_FMT_GBRP16, SWS_CS_ITU709, true };
    AVFrame *rgb = get_frame(&self->frames.rgb);
    if (!rgb || !scale_frame(&self->scalers.to_rgb, frame, &source_format, rgb, &rgb_format))
        return NULL;

    tonemapper_apply(&self->tonemapper, rgb);

    const scale_format output_format = get_output_format(&self->target, SWS_CS_ITU709);
    AVFrame *converted = get_frame(&self->frames.converted);
    if (!converted || !scale_frame(&self->scalers.rgb_to_output, rgb, &rgb_format, converted, &output_format))
        return NULL;

    set_sdr_color_properties(converted, self->target.color_range);
    return converted;
}

static AVFrame *convert_without_tonemapping(frame_converter *self, AVFrame *frame) {
    const frame_converter_target *target = &self->target;
    if (frame->format == target->format && frame->width == target->width && frame->height == target->height)
        return frame;

    const scale_format source_format = get_source_format(frame);
    const scale_format output_format = get_output_format(target, source_format.colorspace);
    AVFrame *converted = get_frame(&self->frames.converted);
    if (!converted || !scale_frame(&self->scalers.to_output, frame, &source_format, converted, &output_format))
        return NULL;
    return converted;
}

AVFrame *frame_converter_convert(frame_converter *self, AVFrame *frame) {
    AVFrame *downloaded = download_frame(self, frame);
    if (!downloaded)
        return NULL;
    return self->target.tonemap ? convert_with_tonemapping(self, downloaded) : convert_without_tonemapping(self, downloaded);
}
