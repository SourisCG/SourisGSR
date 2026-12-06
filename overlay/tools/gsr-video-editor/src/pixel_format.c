#include "pixel_format.h"

#include <libavutil/pixdesc.h>

int pixel_format_depth(enum AVPixelFormat format) {
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(format);
    return desc ? desc->comp[0].depth : 8;
}

bool pixel_format_is_yuv444(enum AVPixelFormat format) {
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(format);
    return desc && !(desc->flags & AV_PIX_FMT_FLAG_RGB) && desc->nb_components >= 3 && desc->log2_chroma_w == 0 && desc->log2_chroma_h == 0;
}

bool pixel_formats_have_same_chroma(enum AVPixelFormat a, enum AVPixelFormat b) {
    const AVPixFmtDescriptor *desc_a = av_pix_fmt_desc_get(a);
    const AVPixFmtDescriptor *desc_b = av_pix_fmt_desc_get(b);
    return desc_a && desc_b && desc_a->log2_chroma_w == desc_b->log2_chroma_w && desc_a->log2_chroma_h == desc_b->log2_chroma_h;
}

bool pixel_formats_have_same_depth_and_chroma(enum AVPixelFormat a, enum AVPixelFormat b) {
    return pixel_format_depth(a) == pixel_format_depth(b) && pixel_formats_have_same_chroma(a, b);
}
