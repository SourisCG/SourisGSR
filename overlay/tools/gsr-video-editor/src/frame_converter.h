#ifndef GSR_FRAME_CONVERTER_H
#define GSR_FRAME_CONVERTER_H

#include "tonemapper.h"

#include <libavutil/frame.h>

#include <stdbool.h>

struct SwsContext;

typedef struct {
    int width;
    int height;
    enum AVPixelFormat format;
    enum AVColorRange color_range;
    bool tonemap;
} frame_converter_target;

typedef struct {
    struct SwsContext *to_output;
    struct SwsContext *to_rgb;
    struct SwsContext *rgb_to_output;
} frame_converter_scalers;

typedef struct {
    AVFrame *downloaded;
    AVFrame *rgb;
    AVFrame *converted;
} frame_converter_frames;

typedef struct {
    frame_converter_target target;
    frame_converter_scalers scalers;
    frame_converter_frames frames;
    tonemapper tonemapper;
    bool tonemapper_initialized;
} frame_converter;

void frame_converter_init(frame_converter *self, const frame_converter_target *target);
void frame_converter_deinit(frame_converter *self);
AVFrame *frame_converter_convert(frame_converter *self, AVFrame *frame);

#endif
