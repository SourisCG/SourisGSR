#ifndef GSR_PIXEL_FORMAT_H
#define GSR_PIXEL_FORMAT_H

#include <libavutil/pixfmt.h>

#include <stdbool.h>

int pixel_format_depth(enum AVPixelFormat format);
bool pixel_format_is_yuv444(enum AVPixelFormat format);
bool pixel_formats_have_same_chroma(enum AVPixelFormat a, enum AVPixelFormat b);
bool pixel_formats_have_same_depth_and_chroma(enum AVPixelFormat a, enum AVPixelFormat b);

#endif
