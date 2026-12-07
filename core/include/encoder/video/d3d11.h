/* SourisGSR — Windows 11 D3D11 Hardware Video Encoder
   Copyright (C) 2026 SourisGSR Contributors
   License: GPL-3.0-only
*/

#ifndef GSR_ENCODER_VIDEO_D3D11_H
#define GSR_ENCODER_VIDEO_D3D11_H

#include "video.h"
#include "souris_win_encode.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    souris_win_encoder encoder_backend;
    gsr_color_depth color_depth;
    bool yuv444;
    const char *codec_name; /* "h264", "hevc", "av1" */
} gsr_video_encoder_d3d11_params;

/* Create a Windows D3D11 hardware/software-fallback video encoder.
   On non-Windows platforms returns NULL. */
gsr_video_encoder* gsr_video_encoder_d3d11_create(const gsr_video_encoder_d3d11_params *params);

/* Submit an acquired & scaled ID3D11Texture2D frame from win_capture to the
   active D3D11 encoder. Safe to call with NULL to clear. */
void gsr_video_encoder_d3d11_submit_texture(void *d3d_device, void *d3d_context, void *d3d_texture);

/* Register the capture ID3D11Device before the encoder starts so FFmpeg wraps
   the same device (zero-copy GPU->GPU frame handoff). */
void gsr_video_encoder_d3d11_set_capture_device(void *d3d_device, void *d3d_context);

/* Test/diagnostic helpers. Return false when the encoder fell back to CPU. */
bool gsr_video_encoder_d3d11_get_hw_device(gsr_video_encoder *encoder, void **device, void **context);
void gsr_video_encoder_d3d11_get_copy_stats(uint64_t *zero_copy_copies, uint64_t *staging_copies);

/* BGRA8 -> NV12 (BT.601) for the CPU fallback path. Exposed for unit tests. */
void gsr_d3d11_bgra_to_nv12(const uint8_t *bgra, int src_pitch,
                            uint8_t *dst_y, int dst_y_pitch,
                            uint8_t *dst_uv, int dst_uv_pitch,
                            int w, int h, bool full_range);

#ifdef __cplusplus
}
#endif

#endif /* GSR_ENCODER_VIDEO_D3D11_H */
