#ifndef GSR_FRAME_CONVERT_H
#define GSR_FRAME_CONVERT_H

#include <libavutil/frame.h>

#include <stdbool.h>

AVFrame *frame_alloc_image(enum AVPixelFormat format, int width, int height);
bool frame_convert(const AVFrame *source, enum AVColorSpace source_colorspace, enum AVColorRange source_range, AVFrame *destination);

#endif
