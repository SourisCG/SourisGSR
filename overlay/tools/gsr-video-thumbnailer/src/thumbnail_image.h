#ifndef GSR_THUMBNAIL_IMAGE_H
#define GSR_THUMBNAIL_IMAGE_H

#include <libavutil/frame.h>

AVFrame *create_thumbnail_image(const AVFrame *video_frame, int max_width, int max_height);

#endif
