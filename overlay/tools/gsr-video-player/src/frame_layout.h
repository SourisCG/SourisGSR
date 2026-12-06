#ifndef GSR_FRAME_LAYOUT_H
#define GSR_FRAME_LAYOUT_H

#include <stdbool.h>
#include <stdint.h>

#define FRAME_LAYOUT_MAX_PLANES 3

typedef enum {
    PLANE_LAYOUT_SEMI_PLANAR = 0,
    PLANE_LAYOUT_PLANAR      = 1,
    PLANE_LAYOUT_PACKED      = 2,
} plane_layout;

typedef struct {
    int bit_depth;
    int low_padding_bits;
    int storage_bits;
} sample_format;

typedef struct {
    int y;
    int cb;
    int cr;
} component_order;

typedef struct {
    int width;
    int height;
    int channels;
} frame_plane;

typedef struct {
    int width;
    int height;
    int chroma_width;
    int chroma_height;
    plane_layout planes;
    component_order order;
    sample_format samples;
} frame_layout;

bool frame_layout_from_pixel_format(int format, int width, int height, frame_layout *layout);
bool frame_layout_from_packed_drm_format(uint32_t drm_format, int width, int height, frame_layout *layout, uint32_t *import_drm_format);
int frame_layout_get_planes(const frame_layout *layout, frame_plane planes[FRAME_LAYOUT_MAX_PLANES]);
bool frame_layouts_have_same_planes(const frame_layout *a, const frame_layout *b);

#endif
