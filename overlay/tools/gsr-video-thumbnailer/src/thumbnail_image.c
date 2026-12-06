#include "thumbnail_image.h"
#include "frame_convert.h"
#include "frame_color.h"

#include <math.h>
#include <stdint.h>

typedef struct {
    int width;
    int height;
} image_size;

static int round_to_even_size(double size) {
    return (int)fmax(2.0, 2.0 * round(size * 0.5));
}

static image_size fit_display_size(const AVFrame *frame, int max_width, int max_height) {
    const AVRational sample_aspect_ratio = frame->sample_aspect_ratio;
    const bool has_sample_aspect_ratio = sample_aspect_ratio.num > 0 && sample_aspect_ratio.den > 0;
    const double display_width = frame->width * (has_sample_aspect_ratio ? av_q2d(sample_aspect_ratio) : 1.0);
    const double scale = fmin(1.0, fmin(max_width / display_width, max_height / (double)frame->height));
    return (image_size){
        .width = round_to_even_size(display_width * scale),
        .height = round_to_even_size(frame->height * scale),
    };
}

static void convert_rgb48_to_sdr(AVFrame *rgb48, const hdr_to_sdr *hdr_to_sdr) {
    for (int y = 0; y < rgb48->height; ++y) {
        uint16_t *row = (uint16_t*)(rgb48->data[0] + (ptrdiff_t)y * rgb48->linesize[0]);
        for (int x = 0; x < rgb48->width * 3; x += 3) {
            float rgb[3] = { row[x] / 65535.0f, row[x + 1] / 65535.0f, row[x + 2] / 65535.0f };
            hdr_to_sdr_apply(hdr_to_sdr, rgb);
            for (int i = 0; i < 3; ++i) {
                row[x + i] = (uint16_t)lrintf(rgb[i] * 65535.0f);
            }
        }
    }
}

AVFrame *create_thumbnail_image(const AVFrame *video_frame, int max_width, int max_height) {
    const hdr_to_sdr hdr_to_sdr = frame_hdr_to_sdr(video_frame);
    const enum AVColorSpace colorspace = frame_colorspace(video_frame, hdr_to_sdr.transfer, video_frame->height);
    const image_size size = fit_display_size(video_frame, max_width, max_height);

    AVFrame *image = frame_alloc_image(AV_PIX_FMT_RGB48, size.width, size.height);
    if (!image || !frame_convert(video_frame, colorspace, frame_color_range(video_frame), image)) {
        av_frame_free(&image);
        return NULL;
    }

    if (hdr_to_sdr.transfer != TRANSFER_SDR)
        convert_rgb48_to_sdr(image, &hdr_to_sdr);
    return image;
}
