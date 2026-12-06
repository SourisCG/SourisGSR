#ifndef GSR_FRAME_COLOR_H
#define GSR_FRAME_COLOR_H

#include "tone_mapping.h"

#include <libavutil/frame.h>

hdr_to_sdr frame_hdr_to_sdr(const AVFrame *frame);
enum AVColorSpace frame_colorspace(const AVFrame *frame, transfer_function transfer, int height);
enum AVColorRange frame_color_range(const AVFrame *frame);

#endif
