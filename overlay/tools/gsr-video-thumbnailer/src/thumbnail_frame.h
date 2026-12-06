#ifndef GSR_THUMBNAIL_FRAME_H
#define GSR_THUMBNAIL_FRAME_H

#include <libavutil/frame.h>

AVFrame *decode_thumbnail_frame(const char *video_filepath);

#endif
