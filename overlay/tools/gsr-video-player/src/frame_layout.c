#include "frame_layout.h"

#include <libavutil/common.h>
#include <libavutil/pixdesc.h>

#include <drm_fourcc.h>

#define UNSUPPORTED_PIX_FMT_FLAGS (AV_PIX_FMT_FLAG_BE | AV_PIX_FMT_FLAG_PAL | AV_PIX_FMT_FLAG_BITSTREAM \
    | AV_PIX_FMT_FLAG_HWACCEL | AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_BAYER | AV_PIX_FMT_FLAG_FLOAT)

#define ORDER_Y_CB_CR { .y = 0, .cb = 1, .cr = 2 }
#define ORDER_Y_CR_CB { .y = 0, .cb = 2, .cr = 1 }
#define ORDER_CR_CB_Y { .y = 2, .cb = 1, .cr = 0 }
#define ORDER_CB_Y_CR { .y = 1, .cb = 0, .cr = 2 }

#define SAMPLES_8BIT        { .bit_depth = 8,  .low_padding_bits = 0, .storage_bits = 8 }
#define SAMPLES_10BIT       { .bit_depth = 10, .low_padding_bits = 0, .storage_bits = 10 }
#define SAMPLES_12BIT_IN_16 { .bit_depth = 12, .low_padding_bits = 4, .storage_bits = 16 }
#define SAMPLES_16BIT       { .bit_depth = 16, .low_padding_bits = 0, .storage_bits = 16 }

typedef struct {
    uint32_t drm_format;
    uint32_t import_drm_format;
    component_order order;
    sample_format samples;
} packed_drm_format;

static const packed_drm_format PACKED_DRM_FORMATS[] = {
    { DRM_FORMAT_AYUV,            DRM_FORMAT_ABGR8888,     ORDER_CR_CB_Y, SAMPLES_8BIT },
    { DRM_FORMAT_XYUV8888,        DRM_FORMAT_XBGR8888,     ORDER_CR_CB_Y, SAMPLES_8BIT },
    { DRM_FORMAT_Y410,            DRM_FORMAT_ABGR2101010,  ORDER_CB_Y_CR, SAMPLES_10BIT },
    { DRM_FORMAT_XVYU2101010,     DRM_FORMAT_XBGR2101010,  ORDER_CB_Y_CR, SAMPLES_10BIT },
    { DRM_FORMAT_Y412,            DRM_FORMAT_ABGR16161616, ORDER_CB_Y_CR, SAMPLES_12BIT_IN_16 },
    { DRM_FORMAT_XVYU12_16161616, DRM_FORMAT_XBGR16161616, ORDER_CB_Y_CR, SAMPLES_12BIT_IN_16 },
    { DRM_FORMAT_Y416,            DRM_FORMAT_ABGR16161616, ORDER_CB_Y_CR, SAMPLES_16BIT },
    { DRM_FORMAT_XVYU16161616,    DRM_FORMAT_XBGR16161616, ORDER_CB_Y_CR, SAMPLES_16BIT },
};

static bool has_planar_chroma(const AVComponentDescriptor *cb, const AVComponentDescriptor *cr, int bytes_per_sample) {
    return cb->plane == 1 && cr->plane == 2
        && cb->step == bytes_per_sample && cr->step == bytes_per_sample
        && cb->offset == 0 && cr->offset == 0;
}

static bool has_interleaved_chroma(const AVComponentDescriptor *cb, const AVComponentDescriptor *cr, int bytes_per_sample) {
    return cb->plane == 1 && cr->plane == 1
        && cb->step == 2 * bytes_per_sample && cr->step == 2 * bytes_per_sample
        && ((cb->offset == 0 && cr->offset == bytes_per_sample) || (cr->offset == 0 && cb->offset == bytes_per_sample));
}

bool frame_layout_from_pixel_format(int format, int width, int height, frame_layout *layout) {
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(format);
    if (!desc || desc->nb_components != 3 || (desc->flags & UNSUPPORTED_PIX_FMT_FLAGS))
        return false;

    const AVComponentDescriptor *y = &desc->comp[0];
    const AVComponentDescriptor *cb = &desc->comp[1];
    const AVComponentDescriptor *cr = &desc->comp[2];
    const int bytes_per_sample = y->depth > 8 ? 2 : 1;
    const bool same_sample_format = cb->depth == y->depth && cr->depth == y->depth && cb->shift == y->shift && cr->shift == y->shift;
    if (y->depth > 16 || !same_sample_format || y->plane != 0 || y->step != bytes_per_sample || y->offset != 0)
        return false;

    const bool planar_chroma = has_planar_chroma(cb, cr, bytes_per_sample);
    if (!planar_chroma && !has_interleaved_chroma(cb, cr, bytes_per_sample))
        return false;

    *layout = (frame_layout){
        .width         = width,
        .height        = height,
        .chroma_width  = AV_CEIL_RSHIFT(width, desc->log2_chroma_w),
        .chroma_height = AV_CEIL_RSHIFT(height, desc->log2_chroma_h),
        .planes        = planar_chroma ? PLANE_LAYOUT_PLANAR : PLANE_LAYOUT_SEMI_PLANAR,
        .order         = planar_chroma || cb->offset < cr->offset ? (component_order)ORDER_Y_CB_CR : (component_order)ORDER_Y_CR_CB,
        .samples       = { .bit_depth = y->depth, .low_padding_bits = y->shift, .storage_bits = bytes_per_sample * 8 },
    };
    return true;
}

bool frame_layout_from_packed_drm_format(uint32_t drm_format, int width, int height, frame_layout *layout, uint32_t *import_drm_format) {
    for (size_t i = 0; i < sizeof(PACKED_DRM_FORMATS) / sizeof(PACKED_DRM_FORMATS[0]); i++) {
        const packed_drm_format *packed = &PACKED_DRM_FORMATS[i];
        if (packed->drm_format != drm_format)
            continue;

        *layout = (frame_layout){
            .width         = width,
            .height        = height,
            .chroma_width  = width,
            .chroma_height = height,
            .planes        = PLANE_LAYOUT_PACKED,
            .order         = packed->order,
            .samples       = packed->samples,
        };
        *import_drm_format = packed->import_drm_format;
        return true;
    }
    return false;
}

int frame_layout_get_planes(const frame_layout *layout, frame_plane planes[FRAME_LAYOUT_MAX_PLANES]) {
    switch (layout->planes) {
    case PLANE_LAYOUT_SEMI_PLANAR:
        planes[0] = (frame_plane){ .width = layout->width, .height = layout->height, .channels = 1 };
        planes[1] = (frame_plane){ .width = layout->chroma_width, .height = layout->chroma_height, .channels = 2 };
        return 2;
    case PLANE_LAYOUT_PLANAR:
        planes[0] = (frame_plane){ .width = layout->width, .height = layout->height, .channels = 1 };
        planes[1] = (frame_plane){ .width = layout->chroma_width, .height = layout->chroma_height, .channels = 1 };
        planes[2] = planes[1];
        return 3;
    case PLANE_LAYOUT_PACKED:
        planes[0] = (frame_plane){ .width = layout->width, .height = layout->height, .channels = 4 };
        return 1;
    }
    return 0;
}

bool frame_layouts_have_same_planes(const frame_layout *a, const frame_layout *b) {
    return a->width == b->width && a->height == b->height
        && a->chroma_width == b->chroma_width && a->chroma_height == b->chroma_height
        && a->planes == b->planes && a->samples.storage_bits == b->samples.storage_bits;
}
