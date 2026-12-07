/* SourisGSR — Windows 11 D3D11 GPU Scaler & Format Converter
   Copyright (C) 2026 SourisGSR Contributors
   License: GPL-3.0-only
*/

#ifndef SOURIS_D3D11_SCALER_H
#define SOURIS_D3D11_SCALER_H

#ifdef _WIN32

#include "../../../include/souris_scaler.h"
#include <d3d11.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SOURIS_D3D11_OUTPUT_BGRA = 0,
    SOURIS_D3D11_OUTPUT_NV12 = 1,
    SOURIS_D3D11_OUTPUT_P010 = 2,
} souris_d3d11_output_format;

typedef struct souris_d3d11_scaler souris_d3d11_scaler;

/* Create a D3D11 GPU scaler bound to |device| and |context|. */
souris_d3d11_scaler* souris_d3d11_scaler_create(ID3D11Device *device, ID3D11DeviceContext *context);

/* Select limited (default) or full range output for the VideoProcessor. */
void souris_d3d11_scaler_set_color_range(souris_d3d11_scaler *scaler, bool full_range);

/* Computes a cheap 64x40 fingerprint of a BGRA capture texture. Used by the
   capture backend to skip re-encoding static content. Returns false when the
   shader pipeline is unavailable (caller should treat the frame as damaged). */
bool souris_d3d11_scaler_hash_texture(souris_d3d11_scaler *scaler, ID3D11Texture2D *src_tex, uint64_t *out_hash);

/* Destroy scaler and release all GPU resources. */
void souris_d3d11_scaler_destroy(souris_d3d11_scaler *scaler);

/* Scale |src_tex| to |dst_w| x |dst_h| using |mode| (Lanczos-3, Bicubic, Area, Bilinear,
   or Auto) + optional Contrast Adaptive Sharpening (|cas_sharpness| in 0.0f..1.0f),
   outputting either BGRA8 or NV12.
   Returns an ID3D11Texture2D* owned by |scaler| (valid until the next call or destroy),
   or NULL on failure. */
ID3D11Texture2D* souris_d3d11_scaler_process(
    souris_d3d11_scaler *scaler,
    ID3D11Texture2D *src_tex,
    int dst_w,
    int dst_h,
    souris_scaler_mode_t mode,
    float cas_sharpness,
    souris_d3d11_output_format out_fmt);

#ifdef __cplusplus
}
#endif

#endif /* _WIN32 */

#endif /* SOURIS_D3D11_SCALER_H */
