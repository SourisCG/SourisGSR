#ifndef GSR_JPEG_WRITER_H
#define GSR_JPEG_WRITER_H

#include <libavutil/frame.h>

#include <stdbool.h>

bool write_jpeg(const AVFrame *image, const char *filepath);

#endif
