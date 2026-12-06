#include "frame_convert.h"

#include <libswscale/swscale.h>

AVFrame *frame_alloc_image(enum AVPixelFormat format, int width, int height) {
    AVFrame *frame = av_frame_alloc();
    if (!frame)
        return NULL;

    frame->format = format;
    frame->width = width;
    frame->height = height;
    if (av_frame_get_buffer(frame, 0) < 0)
        av_frame_free(&frame);
    return frame;
}

bool frame_convert(const AVFrame *source, enum AVColorSpace source_colorspace, enum AVColorRange source_range, AVFrame *destination) {
    struct SwsContext *sws_ctx = sws_getContext(source->width, source->height, source->format,
                                                destination->width, destination->height, destination->format,
                                                SWS_AREA, NULL, NULL, NULL);
    if (!sws_ctx)
        return false;

    sws_setColorspaceDetails(sws_ctx, sws_getCoefficients(source_colorspace), source_range == AVCOL_RANGE_JPEG,
                             sws_getCoefficients(SWS_CS_DEFAULT), 1, 0, 1 << 16, 1 << 16);

    const int scaled_height = sws_scale(sws_ctx, (const uint8_t *const *)source->data, source->linesize, 0, source->height,
                                        destination->data, destination->linesize);
    sws_freeContext(sws_ctx);
    return scaled_height > 0;
}
