#ifndef GSR_VIDEO_SHADER_H
#define GSR_VIDEO_SHADER_H

#include "tone_mapping.h"
#include "frame_layout.h"

#include <stdbool.h>

typedef struct {
    float left, top, right, bottom;
} texture_region;

typedef struct {
    texture_region sample_region;
    plane_layout plane_layout;
    float yuv_to_rgb[9];
    float yuv_offset[3];
    hdr_to_sdr hdr_to_sdr;
} video_shader_params;

typedef struct {
    int knee;
    int shape;
    int max_pq;
    int output_peak_nits;
    int saturation;
} tone_mapping_uniforms;

typedef struct {
    int transfer;
    int peak_nits;
    tone_mapping_uniforms tone_mapping;
} hdr_to_sdr_uniforms;

typedef struct {
    int planes[FRAME_LAYOUT_MAX_PLANES];
    int plane_layout;
    int yuv_to_rgb;
    int yuv_offset;
    int sample_region;
    hdr_to_sdr_uniforms hdr_to_sdr;
} video_shader_uniforms;

typedef struct {
    unsigned int program;
    unsigned int quad_vbo;
    int attr_pos;
    int attr_uv;
    video_shader_uniforms uniforms;
} video_shader;

bool video_shader_init(video_shader *self);
void video_shader_deinit(video_shader *self);
void video_shader_draw(const video_shader *self, const video_shader_params *params, const unsigned int textures[FRAME_LAYOUT_MAX_PLANES]);

#endif
