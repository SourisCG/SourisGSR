#include "../include/souris_scaler.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define strcasecmp _stricmp
#else
#include <strings.h>
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

bool souris_scaler_mode_from_str(const char *str, souris_scaler_mode_t *out_mode) {
    if(!str || !out_mode)
        return false;
    if(strcasecmp(str, "auto") == 0) {
        *out_mode = SOURIS_SCALER_AUTO;
        return true;
    }
    if(strcasecmp(str, "lanczos") == 0 || strcasecmp(str, "lanczos3") == 0) {
        *out_mode = SOURIS_SCALER_LANCZOS;
        return true;
    }
    if(strcasecmp(str, "bicubic") == 0 || strcasecmp(str, "catmull") == 0) {
        *out_mode = SOURIS_SCALER_BICUBIC;
        return true;
    }
    if(strcasecmp(str, "area") == 0 || strcasecmp(str, "box") == 0) {
        *out_mode = SOURIS_SCALER_AREA;
        return true;
    }
    if(strcasecmp(str, "bilinear") == 0 || strcasecmp(str, "linear") == 0) {
        *out_mode = SOURIS_SCALER_BILINEAR;
        return true;
    }
    return false;
}

const char* souris_scaler_mode_to_str(souris_scaler_mode_t mode) {
    switch(mode) {
        case SOURIS_SCALER_AUTO:     return "auto";
        case SOURIS_SCALER_LANCZOS:  return "lanczos";
        case SOURIS_SCALER_BICUBIC:  return "bicubic";
        case SOURIS_SCALER_AREA:     return "area";
        case SOURIS_SCALER_BILINEAR: return "bilinear";
        default:                     return "auto";
    }
}

souris_scaler_mode_t souris_scaler_resolve_mode(souris_scaler_mode_t requested,
                                                int src_w, int src_h,
                                                int dst_w, int dst_h) {
    if(src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0)
        return requested == SOURIS_SCALER_AUTO ? SOURIS_SCALER_LANCZOS : requested;

    if(src_w == dst_w && src_h == dst_h)
        return SOURIS_SCALER_BILINEAR;

    if(requested != SOURIS_SCALER_AUTO)
        return requested;

    const float ratio_x = (float)src_w / (float)dst_w;
    const float ratio_y = (float)src_h / (float)dst_h;
    const float max_ratio = ratio_x > ratio_y ? ratio_x : ratio_y;

    if(max_ratio > 2.05f)
        return SOURIS_SCALER_AREA;
    return SOURIS_SCALER_LANCZOS;
}

static inline int align_even(int v) {
    if(v < 2) return 2;
    return (v + 1) & ~1;
}

void souris_scaler_fit_aspect_even(int src_w, int src_h,
                                   int req_w, int req_h,
                                   int *out_w, int *out_h) {
    if(!out_w || !out_h)
        return;

    if(req_w <= 0 && req_h <= 0) {
        *out_w = align_even(src_w > 0 ? src_w : 1920);
        *out_h = align_even(src_h > 0 ? src_h : 1080);
        return;
    }

    if(src_w <= 0 || src_h <= 0) {
        if(req_w > 0 && req_h > 0) {
            *out_w = align_even(req_w);
            *out_h = align_even(req_h);
        } else if(req_h > 0) {
            *out_h = align_even(req_h);
            *out_w = align_even((req_h * 16 + 4) / 9);
        } else {
            *out_w = align_even(req_w);
            *out_h = align_even((req_w * 9 + 8) / 16);
        }
        return;
    }

    /* Never upscale above native source dimensions */
    if(req_h > 0 && req_h >= src_h && (req_w <= 0 || req_w >= src_w)) {
        *out_w = align_even(src_w);
        *out_h = align_even(src_h);
        return;
    }

    double scale = 1.0;
    if(req_w > 0 && req_h > 0) {
        const double sx = (double)req_w / (double)src_w;
        const double sy = (double)req_h / (double)src_h;
        scale = sx < sy ? sx : sy;
    } else if(req_h > 0) {
        scale = (double)req_h / (double)src_h;
    } else if(req_w > 0) {
        scale = (double)req_w / (double)src_w;
    }

    if(scale > 1.0)
        scale = 1.0;

    int w = (int)llround((double)src_w * scale);
    int h = (int)llround((double)src_h * scale);
    *out_w = align_even(w);
    *out_h = align_even(h);
}

bool souris_scaler_parse_resolution(const char *spec,
                                    int src_w, int src_h,
                                    int *out_dst_w, int *out_dst_h,
                                    souris_res_preset_t *out_preset) {
    if(!spec || !*spec || !out_dst_w || !out_dst_h)
        return false;

    souris_res_preset_t preset = SOURIS_RES_PRESET_CUSTOM;
    int target_h = 0;

    if(strcasecmp(spec, "native") == 0 || strcasecmp(spec, "0x0") == 0) {
        preset = SOURIS_RES_PRESET_NATIVE;
        *out_dst_w = src_w > 0 ? align_even(src_w) : 0;
        *out_dst_h = src_h > 0 ? align_even(src_h) : 0;
        if(out_preset) *out_preset = preset;
        return true;
    } else if(strcasecmp(spec, "2160p") == 0 || strcasecmp(spec, "4k") == 0) {
        preset = SOURIS_RES_PRESET_2160P;
        target_h = 2160;
    } else if(strcasecmp(spec, "1440p") == 0 || strcasecmp(spec, "2k") == 0 || strcasecmp(spec, "qhd") == 0) {
        preset = SOURIS_RES_PRESET_1440P;
        target_h = 1440;
    } else if(strcasecmp(spec, "1080p") == 0 || strcasecmp(spec, "fhd") == 0) {
        preset = SOURIS_RES_PRESET_1080P;
        target_h = 1080;
    } else if(strcasecmp(spec, "900p") == 0) {
        preset = SOURIS_RES_PRESET_900P;
        target_h = 900;
    } else if(strcasecmp(spec, "720p") == 0 || strcasecmp(spec, "hd") == 0) {
        preset = SOURIS_RES_PRESET_720P;
        target_h = 720;
    }

    if(target_h > 0) {
        if(src_w > 0 && src_h > 0) {
            souris_scaler_fit_aspect_even(src_w, src_h, 0, target_h, out_dst_w, out_dst_h);
        } else {
            /* Compute standard 16:9 bounding box (e.g. 3840x2160, 2560x1440, 1920x1080, 1600x900, 1280x720);
               capture_setup / recorder fits aspect ratio automatically to the source box. */
            *out_dst_h = align_even(target_h);
            *out_dst_w = align_even((target_h * 16 + 4) / 9);
        }
        if(out_preset) *out_preset = preset;
        return true;
    }

    int w = 0, h = 0;
    char extra = '\0';
    if(sscanf(spec, "%dx%d%c", &w, &h, &extra) == 2 || sscanf(spec, "%dX%d%c", &w, &h, &extra) == 2) {
        if(w <= 0 || h <= 0 || w > 16384 || h > 16384)
            return false;
        if(src_w > 0 && src_h > 0) {
            souris_scaler_fit_aspect_even(src_w, src_h, w, h, out_dst_w, out_dst_h);
        } else {
            *out_dst_w = align_even(w);
            *out_dst_h = align_even(h);
        }
        if(out_preset) *out_preset = SOURIS_RES_PRESET_CUSTOM;
        return true;
    }

    return false;
}

int64_t souris_scaler_recommend_bitrate_bps(int width, int height, int fps,
                                            int quality_level, bool is_hevc_or_av1) {
    if(width <= 0) width = 1920;
    if(height <= 0) height = 1080;
    if(fps <= 0) fps = 60;

    /* Bits-per-pixel-per-frame baseline at 1080p60:
       medium:    ~0.065 bpp -> ~8.0 Mbps
       high:      ~0.115 bpp -> ~14.3 Mbps
       very_high: ~0.180 bpp -> ~22.4 Mbps
       ultra:     ~0.280 bpp -> ~34.8 Mbps
       For lower resolutions (e.g. 720p), sub-linear power scaling (pow 0.82)
       allocates higher bits-per-pixel so fine UI/text edges stay razor sharp. */
    double bpp = 0.14;
    switch(quality_level) {
        case 0: bpp = 0.075; break; /* medium */
        case 1: bpp = 0.125; break; /* high */
        case 2: bpp = 0.195; break; /* very_high */
        default: bpp = 0.285; break; /* ultra */
    }

    if(is_hevc_or_av1)
        bpp *= 0.78;

    const double ref_pixels = 1920.0 * 1080.0;
    const double cur_pixels = (double)width * (double)height;
    const double pixel_scale = pow(cur_pixels / ref_pixels, 0.82);
    const double fps_scale = pow((double)fps / 60.0, 0.75);

    double bps = ref_pixels * 60.0 * bpp * pixel_scale * fps_scale;
    if(bps < 3500000.0)
        bps = 3500000.0; /* Never drop below 3.5 Mbps even for 720p30 */
    if(bps > 120000000.0)
        bps = 120000000.0;
    return (int64_t)llround(bps);
}

/* =========================================================================
 * CPU Reference Implementation (Lanczos-3, Bicubic, Area, Bilinear + CAS)
 * ========================================================================= */

static inline float sinc_norm(float x) {
    if(fabsf(x) < 1e-5f)
        return 1.0f;
    const float pix = (float)M_PI * x;
    return sinf(pix) / pix;
}

static inline float lanczos3_weight(float x) {
    const float ax = fabsf(x);
    if(ax >= 3.0f)
        return 0.0f;
    return sinc_norm(x) * sinc_norm(x / 3.0f);
}

static inline float catmull_rom_weight(float x) {
    const float ax = fabsf(x);
    if(ax <= 1.0f)
        return 1.5f * ax * ax * ax - 2.5f * ax * ax + 1.0f;
    if(ax < 2.0f)
        return -0.5f * ax * ax * ax + 2.5f * ax * ax - 4.0f * ax + 2.0f;
    return 0.0f;
}

static inline int clamp_idx(int v, int limit) {
    if(v < 0) return 0;
    if(v >= limit) return limit - 1;
    return v;
}

static inline uint8_t clamp_u8_float(float v) {
    if(v <= 0.0f) return 0;
    if(v >= 255.0f) return 255;
    return (uint8_t)(v + 0.5f);
}

static void apply_cas_rgba_inplace(uint8_t *rgba, int w, int h, int stride, float sharpness) {
    if(!rgba || w < 3 || h < 3 || sharpness <= 0.001f)
        return;
    if(sharpness > 1.0f)
        sharpness = 1.0f;

    uint8_t *copy = (uint8_t*)malloc((size_t)stride * (size_t)h);
    if(!copy)
        return;
    memcpy(copy, rgba, (size_t)stride * (size_t)h);

    /* AMD FidelityFX Contrast Adaptive Sharpening (CAS) lobe:
       peak weight in [-0.125, -0.2] scaled by sharpness */
    const float peak = -0.125f - 0.075f * sharpness;

    for(int y = 1; y < h - 1; ++y) {
        const uint8_t *row_p = copy + (size_t)(y - 1) * (size_t)stride;
        const uint8_t *row_c = copy + (size_t)y * (size_t)stride;
        const uint8_t *row_n = copy + (size_t)(y + 1) * (size_t)stride;
        uint8_t *dst_row = rgba + (size_t)y * (size_t)stride;

        for(int x = 1; x < w - 1; ++x) {
            for(int c = 0; c < 3; ++c) {
                const float b = (float)row_p[x * 4 + c] * (1.0f / 255.0f);
                const float d = (float)row_c[(x - 1) * 4 + c] * (1.0f / 255.0f);
                const float e = (float)row_c[x * 4 + c] * (1.0f / 255.0f);
                const float f = (float)row_c[(x + 1) * 4 + c] * (1.0f / 255.0f);
                const float h_val = (float)row_n[x * 4 + c] * (1.0f / 255.0f);

                float mn = e;
                if(b < mn) mn = b;
                if(d < mn) mn = d;
                if(f < mn) mn = f;
                if(h_val < mn) mn = h_val;

                float mx = e;
                if(b > mx) mx = b;
                if(d > mx) mx = d;
                if(f > mx) mx = f;
                if(h_val > mx) mx = h_val;

                const float d_min = mn;
                const float d_max = 1.0f - mx;
                const float amp = (mx > 1e-4f) ? sqrtf((d_min < d_max ? d_min : d_max) / mx) : 0.0f;
                const float w_lobe = amp * peak;
                const float out = (w_lobe * (b + d + f + h_val) + e) / (4.0f * w_lobe + 1.0f);
                dst_row[x * 4 + c] = clamp_u8_float(out * 255.0f);
            }
        }
    }

    free(copy);
}

void souris_scaler_scale_rgba_cpu(const uint8_t *src_rgba, int src_w, int src_h, int src_stride,
                                  uint8_t *dst_rgba, int dst_w, int dst_h, int dst_stride,
                                  souris_scaler_mode_t mode, float cas_sharpness) {
    if(!src_rgba || !dst_rgba || src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0)
        return;

    const souris_scaler_mode_t resolved = souris_scaler_resolve_mode(mode, src_w, src_h, dst_w, dst_h);

    if(src_w == dst_w && src_h == dst_h) {
        for(int y = 0; y < dst_h; ++y) {
            memcpy(dst_rgba + (size_t)y * (size_t)dst_stride,
                   src_rgba + (size_t)y * (size_t)src_stride,
                   (size_t)dst_w * 4);
        }
        if(cas_sharpness > 0.001f)
            apply_cas_rgba_inplace(dst_rgba, dst_w, dst_h, dst_stride, cas_sharpness);
        return;
    }

    const float scale_x = (float)src_w / (float)dst_w;
    const float scale_y = (float)src_h / (float)dst_h;

    for(int dy = 0; dy < dst_h; ++dy) {
        uint8_t *dst_row = dst_rgba + (size_t)dy * (size_t)dst_stride;
        const float src_cy = ((float)dy + 0.5f) * scale_y - 0.5f;

        for(int dx = 0; dx < dst_w; ++dx) {
            const float src_cx = ((float)dx + 0.5f) * scale_x - 0.5f;

            if(resolved == SOURIS_SCALER_BILINEAR) {
                const int x0 = clamp_idx((int)floorf(src_cx), src_w);
                const int y0 = clamp_idx((int)floorf(src_cy), src_h);
                const int x1 = clamp_idx(x0 + 1, src_w);
                const int y1 = clamp_idx(y0 + 1, src_h);
                const float fx = src_cx - floorf(src_cx);
                const float fy = src_cy - floorf(src_cy);

                const uint8_t *p00 = src_rgba + (size_t)y0 * (size_t)src_stride + (size_t)x0 * 4;
                const uint8_t *p10 = src_rgba + (size_t)y0 * (size_t)src_stride + (size_t)x1 * 4;
                const uint8_t *p01 = src_rgba + (size_t)y1 * (size_t)src_stride + (size_t)x0 * 4;
                const uint8_t *p11 = src_rgba + (size_t)y1 * (size_t)src_stride + (size_t)x1 * 4;

                for(int c = 0; c < 4; ++c) {
                    const float top = (float)p00[c] * (1.0f - fx) + (float)p10[c] * fx;
                    const float bot = (float)p01[c] * (1.0f - fx) + (float)p11[c] * fx;
                    dst_row[dx * 4 + c] = clamp_u8_float(top * (1.0f - fy) + bot * fy);
                }
            } else if(resolved == SOURIS_SCALER_AREA) {
                /* Exact box integration over [dx * scale_x, (dx + 1) * scale_x] x [dy * scale_y, (dy + 1) * scale_y] */
                const float x_start = (float)dx * scale_x;
                const float x_end   = (float)(dx + 1) * scale_x;
                const float y_start = (float)dy * scale_y;
                const float y_end   = (float)(dy + 1) * scale_y;

                const int ix0 = clamp_idx((int)floorf(x_start), src_w);
                const int ix1 = clamp_idx((int)ceilf(x_end) - 1, src_w);
                const int iy0 = clamp_idx((int)floorf(y_start), src_h);
                const int iy1 = clamp_idx((int)ceilf(y_end) - 1, src_h);

                float accum[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                float total_w = 0.0f;

                for(int sy = iy0; sy <= iy1; ++sy) {
                    const float wy0 = (float)sy > y_start ? (float)sy : y_start;
                    const float wy1 = (float)(sy + 1) < y_end ? (float)(sy + 1) : y_end;
                    const float wy = wy1 - wy0;
                    if(wy <= 0.0f) continue;

                    const uint8_t *srow = src_rgba + (size_t)sy * (size_t)src_stride;
                    for(int sx = ix0; sx <= ix1; ++sx) {
                        const float wx0 = (float)sx > x_start ? (float)sx : x_start;
                        const float wx1 = (float)(sx + 1) < x_end ? (float)(sx + 1) : x_end;
                        const float w = (wx1 - wx0) * wy;
                        if(w <= 0.0f) continue;

                        const uint8_t *sp = srow + (size_t)sx * 4;
                        accum[0] += (float)sp[0] * w;
                        accum[1] += (float)sp[1] * w;
                        accum[2] += (float)sp[2] * w;
                        accum[3] += (float)sp[3] * w;
                        total_w += w;
                    }
                }

                const float inv_w = total_w > 1e-6f ? (1.0f / total_w) : 1.0f;
                for(int c = 0; c < 4; ++c)
                    dst_row[dx * 4 + c] = clamp_u8_float(accum[c] * inv_w);
            } else {
                /* Separable Lanczos-3 or Catmull-Rom Bicubic with anti-aliasing filter support
                   scaled by downscale factor `filter_scale = max(1.0, scale)` */
                const bool use_lanczos = (resolved == SOURIS_SCALER_LANCZOS);
                const float base_radius = use_lanczos ? 3.0f : 2.0f;
                const float filter_scale_x = scale_x > 1.0f ? scale_x : 1.0f;
                const float filter_scale_y = scale_y > 1.0f ? scale_y : 1.0f;
                const float support_x = base_radius * filter_scale_x;
                const float support_y = base_radius * filter_scale_y;

                const int ix0 = (int)floorf(src_cx - support_x);
                const int ix1 = (int)ceilf(src_cx + support_x);
                const int iy0 = (int)floorf(src_cy - support_y);
                const int iy1 = (int)ceilf(src_cy + support_y);

                float accum[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                float total_w = 0.0f;

                for(int sy = iy0; sy <= iy1; ++sy) {
                    const float dy_norm = ((float)sy - src_cy) / filter_scale_y;
                    const float wy = use_lanczos ? lanczos3_weight(dy_norm) : catmull_rom_weight(dy_norm);
                    if(fabsf(wy) < 1e-6f)
                        continue;

                    const int csy = clamp_idx(sy, src_h);
                    const uint8_t *srow = src_rgba + (size_t)csy * (size_t)src_stride;

                    for(int sx = ix0; sx <= ix1; ++sx) {
                        const float dx_norm = ((float)sx - src_cx) / filter_scale_x;
                        const float wx = use_lanczos ? lanczos3_weight(dx_norm) : catmull_rom_weight(dx_norm);
                        const float w = wx * wy;
                        if(fabsf(w) < 1e-6f)
                            continue;

                        const int csx = clamp_idx(sx, src_w);
                        const uint8_t *sp = srow + (size_t)csx * 4;
                        accum[0] += (float)sp[0] * w;
                        accum[1] += (float)sp[1] * w;
                        accum[2] += (float)sp[2] * w;
                        accum[3] += (float)sp[3] * w;
                        total_w += w;
                    }
                }

                const float inv_w = fabsf(total_w) > 1e-6f ? (1.0f / total_w) : 1.0f;
                for(int c = 0; c < 4; ++c)
                    dst_row[dx * 4 + c] = clamp_u8_float(accum[c] * inv_w);
            }
        }
    }

    if(cas_sharpness > 0.001f)
        apply_cas_rgba_inplace(dst_rgba, dst_w, dst_h, dst_stride, cas_sharpness);
}

double souris_scaler_compute_psnr_rgba(const uint8_t *img_a, const uint8_t *img_b,
                                       int width, int height, int stride) {
    if(!img_a || !img_b || width <= 0 || height <= 0)
        return 0.0;

    double mse = 0.0;
    size_t count = 0;
    for(int y = 0; y < height; ++y) {
        const uint8_t *ra = img_a + (size_t)y * (size_t)stride;
        const uint8_t *rb = img_b + (size_t)y * (size_t)stride;
        for(int x = 0; x < width; ++x) {
            for(int c = 0; c < 3; ++c) {
                double diff = (double)ra[x * 4 + c] - (double)rb[x * 4 + c];
                mse += diff * diff;
                ++count;
            }
        }
    }
    if(count == 0 || mse <= 1e-9)
        return 99.0;
    mse /= (double)count;
    return 10.0 * log10((255.0 * 255.0) / mse);
}

double souris_scaler_compute_edge_sharpness_rgba(const uint8_t *rgba,
                                                 int width, int height, int stride) {
    if(!rgba || width < 3 || height < 3)
        return 0.0;

    double grad_sum = 0.0;
    size_t count = 0;
    for(int y = 1; y < height - 1; ++y) {
        const uint8_t *row_p = rgba + (size_t)(y - 1) * (size_t)stride;
        const uint8_t *row_c = rgba + (size_t)y * (size_t)stride;
        const uint8_t *row_n = rgba + (size_t)(y + 1) * (size_t)stride;

        for(int x = 1; x < width - 1; ++x) {
            const double luma_l = 0.2126 * row_c[(x - 1) * 4] + 0.7152 * row_c[(x - 1) * 4 + 1] + 0.0722 * row_c[(x - 1) * 4 + 2];
            const double luma_r = 0.2126 * row_c[(x + 1) * 4] + 0.7152 * row_c[(x + 1) * 4 + 1] + 0.0722 * row_c[(x + 1) * 4 + 2];
            const double luma_u = 0.2126 * row_p[x * 4] + 0.7152 * row_p[x * 4 + 1] + 0.0722 * row_p[x * 4 + 2];
            const double luma_d = 0.2126 * row_n[x * 4] + 0.7152 * row_n[x * 4 + 1] + 0.0722 * row_n[x * 4 + 2];
            const double gx = luma_r - luma_l;
            const double gy = luma_d - luma_u;
            grad_sum += sqrt(gx * gx + gy * gy);
            ++count;
        }
    }
    return count > 0 ? (grad_sum / (double)count) : 0.0;
}

static const char SOURIS_HLSL_SCALER_SOURCE[] =
"cbuffer ScalerParams : register(b0) {\n"
"    float2 src_size;\n"
"    float2 dst_size;\n"
"    int scaler_mode; /* 1=Lanczos3, 2=Bicubic, 3=Area, 4=Bilinear */\n"
"    float cas_sharpness;\n"
"    float2 _pad;\n"
"};\n"
"Texture2D<float4> SrcTex : register(t0);\n"
"SamplerState LinearSampler : register(s0);\n"
"\n"
"float sinc_norm(float x) {\n"
"    x = abs(x);\n"
"    if (x < 1e-4) return 1.0;\n"
"    float pix = 3.14159265 * x;\n"
"    return sin(pix) / pix;\n"
"}\n"
"float lanczos3(float x) {\n"
"    x = abs(x);\n"
"    if (x >= 3.0) return 0.0;\n"
"    return sinc_norm(x) * sinc_norm(x / 3.0);\n"
"}\n"
"float4 SampleLanczos3(float2 uv) {\n"
"    float2 texel = 1.0 / src_size;\n"
"    float2 scale = max(src_size / dst_size, float2(1.0, 1.0));\n"
"    float2 step_uv = texel * scale * 0.5;\n"
"    float4 sum = float4(0, 0, 0, 0);\n"
"    float wsum = 0.0;\n"
"    [unroll] for (int y = -2; y <= 2; ++y) {\n"
"        float wy = lanczos3((float)y * 0.6);\n"
"        [unroll] for (int x = -2; x <= 2; ++x) {\n"
"            float w = wy * lanczos3((float)x * 0.6);\n"
"            sum += SrcTex.SampleLevel(LinearSampler, uv + float2(x, y) * step_uv, 0) * w;\n"
"            wsum += w;\n"
"        }\n"
"    }\n"
"    return sum / max(wsum, 1e-5);\n"
"}\n"
"float4 ApplyCAS(float2 uv, float3 center) {\n"
"    if (cas_sharpness <= 0.001) return float4(center, 1.0);\n"
"    float2 step_uv = 1.0 / dst_size;\n"
"    float3 b = SrcTex.SampleLevel(LinearSampler, uv + float2(0, -step_uv.y), 0).rgb;\n"
"    float3 d = SrcTex.SampleLevel(LinearSampler, uv + float2(-step_uv.x, 0), 0).rgb;\n"
"    float3 f = SrcTex.SampleLevel(LinearSampler, uv + float2(step_uv.x, 0), 0).rgb;\n"
"    float3 h = SrcTex.SampleLevel(LinearSampler, uv + float2(0, step_uv.y), 0).rgb;\n"
"    float3 mn = min(center, min(min(b, d), min(f, h)));\n"
"    float3 mx = max(center, max(max(b, d), max(f, h)));\n"
"    float3 amp = sqrt(saturate(min(mn, 1.0 - mx) / max(mx, 1e-4)));\n"
"    float3 w = amp * (-0.125 - 0.075 * saturate(cas_sharpness));\n"
"    float3 res = saturate((w * (b + d + f + h) + center) / (4.0 * w + 1.0));\n"
"    return float4(res, 1.0);\n"
"}\n";

const char* souris_scaler_get_hlsl_source(void) {
    return SOURIS_HLSL_SCALER_SOURCE;
}

