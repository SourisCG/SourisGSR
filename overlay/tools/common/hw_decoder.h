#ifndef GSR_HW_DECODER_H
#define GSR_HW_DECODER_H

#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>

const AVCodec *find_hw_decoder(enum AVCodecID codec_id, enum AVHWDeviceType hw_type, enum AVPixelFormat hw_pix_fmt);

#endif
