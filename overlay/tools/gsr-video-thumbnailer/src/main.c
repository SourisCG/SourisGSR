#include "thumbnail_frame.h"
#include "thumbnail_image.h"
#include "jpeg_writer.h"

#include <libavutil/log.h>

#include <stdbool.h>
#include <stdio.h>

#define THUMBNAIL_MAX_WIDTH  640
#define THUMBNAIL_MAX_HEIGHT 360

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: %s <video-filepath> <output-jpeg-filepath>\n", argv[0]);
        return 1;
    }

    av_log_set_level(AV_LOG_ERROR);

    AVFrame *video_frame = decode_thumbnail_frame(argv[1]);
    if (!video_frame)
        return 1;

    AVFrame *image = create_thumbnail_image(video_frame, THUMBNAIL_MAX_WIDTH, THUMBNAIL_MAX_HEIGHT);
    av_frame_free(&video_frame);
    if (!image)
        return 1;

    const bool written = write_jpeg(image, argv[2]);
    av_frame_free(&image);
    return written ? 0 : 1;
}
