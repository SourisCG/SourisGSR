#ifndef SOURIS_SCALER_H
#define SOURIS_SCALER_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* High-Quality Downscaling & Resolution Presets for SourisGSR
 *
 * Fixes blurry downscaling in upstream GSR when recording at resolutions
 * lower than the native monitor/window resolution:
 * - SOURIS_SCALER_AUTO:
 *     * 1:1 (native)     -> Bilinear (zero overhead)
 *     * <= 2.0x downscale -> Lanczos-3 / Catmull-Rom 9-tap + light CAS
 *     * >  2.0x downscale -> Multi-tap Area/Box integration + Catmull-Rom + CAS
 * - SOURIS_SCALER_LANCZOS:  Separable/2D Lanczos-3 kernel (sharpest text/HUDs)
 * - SOURIS_SCALER_BICUBIC:  Catmull-Rom bicubic 9-tap filter
 * - SOURIS_SCALER_AREA:     Box/area pixel integration (anti-aliased >2x downscale)
 * - SOURIS_SCALER_BILINEAR: Legacy single-tap GL_LINEAR
 */

typedef enum {
    SOURIS_SCALER_AUTO = 0,
    SOURIS_SCALER_LANCZOS = 1,
    SOURIS_SCALER_BICUBIC = 2,
    SOURIS_SCALER_AREA = 3,
    SOURIS_SCALER_BILINEAR = 4,
} souris_scaler_mode_t;

typedef enum {
    SOURIS_RES_PRESET_NATIVE = 0,
    SOURIS_RES_PRESET_2160P = 1,
    SOURIS_RES_PRESET_1440P = 2,
    SOURIS_RES_PRESET_1080P = 3,
    SOURIS_RES_PRESET_900P = 4,
    SOURIS_RES_PRESET_720P = 5,
    SOURIS_RES_PRESET_CUSTOM = 6,
} souris_res_preset_t;

/* Parse scaler mode string ("auto", "lanczos", "bicubic", "area", "bilinear").
   Returns true on valid name and writes `out_mode`. */
bool souris_scaler_mode_from_str(const char *str, souris_scaler_mode_t *out_mode);
const char* souris_scaler_mode_to_str(souris_scaler_mode_t mode);

/* Choose concrete scaler algorithm when mode == SOURIS_SCALER_AUTO given source
   and destination dimensions. */
souris_scaler_mode_t souris_scaler_resolve_mode(souris_scaler_mode_t requested,
                                                int src_w, int src_h,
                                                int dst_w, int dst_h);

/* Parse a `-s` resolution specification:
   Supports presets ("native", "2160p"/"4k", "1440p"/"2k", "1080p", "900p", "720p")
   or explicit "WxH" (e.g. "1920x1080", "1280x720").
   When a preset height is given (e.g. "720p") and `src_w`/`src_h` are known (>0),
   computes aspect-ratio-preserving dimensions aligned to even (mod-2) numbers and
   never upscales above native resolution. If `src_w`/`src_h` are 0 yet, assumes 16:9
   base dimensions and stores the target height so it can be resolved once capture starts. */
bool souris_scaler_parse_resolution(const char *spec,
                                    int src_w, int src_h,
                                    int *out_dst_w, int *out_dst_h,
                                    souris_res_preset_t *out_preset);

/* Given a source size (`src_w`, `src_h`) and a requested target boundary (`req_w`, `req_h`),
   compute the aspect-ratio-preserving output dimensions aligned to mod-2, never exceeding
   source dimensions. */
void souris_scaler_fit_aspect_even(int src_w, int src_h,
                                   int req_w, int req_h,
                                   int *out_w, int *out_h);

/* Compute recommended video bitrate in bits/sec proportional to output pixels,
   frame rate, quality preset (0=medium, 1=high, 2=very_high, 3=ultra), and codec
   (0=h264, 1=hevc/av1). Ensures downscaled 720p/1080p recordings get crisp,
   artifact-free bitrates without wasting bandwidth or starving VBR. */
int64_t souris_scaler_recommend_bitrate_bps(int width, int height, int fps,
                                            int quality_level, bool is_hevc_or_av1);

/* Return HLSL shader source code implementing Lanczos-3, Catmull-Rom Bicubic,
   Area/Box integration, CAS sharpening, and BT.709/BT.601 RGB->NV12 conversion
   for the Windows 11 D3D11 backend. */
const char* souris_scaler_get_hlsl_source(void);

/* CPU reference implementation of the SourisGSR scaler (RGBA8 -> RGBA8) with
   optional Contrast Adaptive Sharpening (`cas_sharpness` in 0.0f .. 1.0f).
   Used for unit testing, PSNR/SSIM verification, and software fallback paths. */
void souris_scaler_scale_rgba_cpu(const uint8_t *src_rgba, int src_w, int src_h, int src_stride,
                                  uint8_t *dst_rgba, int dst_w, int dst_h, int dst_stride,
                                  souris_scaler_mode_t mode, float cas_sharpness);

/* Compute Peak Signal-to-Noise Ratio (PSNR in dB) between two RGBA8 images of equal size. */
double souris_scaler_compute_psnr_rgba(const uint8_t *img_a, const uint8_t *img_b,
                                       int width, int height, int stride);

/* Compute mean gradient magnitude (edge sharpness metric) of the luma channel. */
double souris_scaler_compute_edge_sharpness_rgba(const uint8_t *rgba,
                                                 int width, int height, int stride);

#ifdef __cplusplus
}
#endif

#endif /* SOURIS_SCALER_H */

