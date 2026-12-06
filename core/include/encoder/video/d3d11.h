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

#ifdef __cplusplus
}
#endif

#endif /* GSR_ENCODER_VIDEO_D3D11_H */
