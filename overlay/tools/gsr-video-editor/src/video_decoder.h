#ifndef GSR_VIDEO_DECODER_H
#define GSR_VIDEO_DECODER_H

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>

AVCodecContext *video_decoder_open(const AVStream *stream, AVBufferRef *device_ctx);
AVCodecContext *video_decoder_open_cuvid_resized(const AVStream *stream, AVBufferRef *cuda_device_ctx, int width, int height);

#endif
