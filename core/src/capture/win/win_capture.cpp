#ifdef _WIN32

#include "../../../include/capture/win_capture.h"
#include "../../../include/encoder/video/d3d11.h"
#include "../../../include/platform/platform.h"
#include "../../../include/log.h"
#include "d3d11_scaler.h"
#include <windows.h>
#include <d3d11.h>
#include <stdlib.h>
#include <string.h>

extern "C" {

struct souris_wgc_session;
int souris_wgc_is_supported(void);
souris_wgc_session* souris_wgc_session_create(unsigned long long hwnd, int monitor_index, int *out_width, int *out_height);
souris_wgc_session* souris_wgc_session_create_from_picker(unsigned long long owner_hwnd, int *out_width, int *out_height);
souris_wgc_session* souris_wgc_session_create_from_picker_ex(unsigned long long owner_hwnd, int *out_width, int *out_height, int *out_result);
void souris_wgc_session_set_cursor_enabled(souris_wgc_session *s, bool enabled);
void souris_wgc_session_set_min_update_interval(souris_wgc_session *s, int fps);
uint64_t souris_wgc_session_frame_id(souris_wgc_session *s);
void* souris_wgc_session_get_device(souris_wgc_session *s);
void* souris_wgc_session_get_context(souris_wgc_session *s);
void souris_wgc_session_get_content_size(souris_wgc_session *s, int *out_width, int *out_height);
void souris_wgc_session_start(souris_wgc_session *s);
void* souris_wgc_session_acquire(souris_wgc_session *s);
void souris_wgc_texture_release(void *texture);
void souris_wgc_session_destroy(souris_wgc_session *s);

struct souris_dxgi_session;
souris_dxgi_session* souris_dxgi_session_create(int monitor_index, int *out_width, int *out_height);
void* souris_dxgi_session_get_device(souris_dxgi_session *s);
void* souris_dxgi_session_get_context(souris_dxgi_session *s);
void* souris_dxgi_session_acquire(souris_dxgi_session *s, int timeout_ms);
void souris_dxgi_session_set_target_fps(souris_dxgi_session *s, int fps);
void souris_dxgi_session_set_cursor_enabled(souris_dxgi_session *s, bool enabled);
void souris_dxgi_frame_release(void *texture);
void souris_dxgi_session_destroy(souris_dxgi_session *s);

typedef struct {
    souris_win_capture_params params;
    souris_wgc_session *wgc;
    souris_dxgi_session *dxgi;
    souris_d3d11_scaler *scaler;
    ID3D11Device *d3d_device;
    ID3D11DeviceContext *d3d_context;
    ID3D11Texture2D *crop_tex;
    DXGI_FORMAT crop_fmt;
    int crop_x;
    int crop_y;
    int crop_w;
    int crop_h;
    bool has_region;
    int width;
    int height;
    bool using_wgc;
    /* Damage tracking: WGC delivers frames even when content is static, so a
       cheap fingerprint avoids re-encoding and burning NVENC bandwidth. */
    bool pending_damage;
    bool has_last_hash;
    uint64_t last_hash;
    uint64_t last_wgc_frame_id;
    ID3D11Texture2D *pending_tex;
    uint64_t frames_captured;
    uint64_t frames_damaged;
    uint64_t scaler_time_ns;
    uint64_t fingerprint_readbacks;
    int output_width;
    int output_height;
    platform_mmcss_token mmcss;
    bool mmcss_registered;
    double wgc_start_time;
    bool wgc_fallback_attempted;
} gsr_capture_win_priv;

static void gsr_capture_win_try_dxgi_fallback(gsr_capture_win_priv *priv) {
    if (!priv || priv->params.use_picker || priv->params.hwnd != 0 || priv->wgc_fallback_attempted)
        return;
    priv->wgc_fallback_attempted = true;

    int dxgi_w = 0, dxgi_h = 0;
    souris_dxgi_session *dxgi = souris_dxgi_session_create(priv->params.monitor_index, &dxgi_w, &dxgi_h);
    if (!dxgi)
        return;

    gsr_video_encoder_d3d11_submit_texture(NULL, NULL, NULL);
    if (priv->crop_tex) {
        priv->crop_tex->Release();
        priv->crop_tex = NULL;
        priv->crop_fmt = DXGI_FORMAT_UNKNOWN;
    }
    if (priv->scaler) {
        souris_d3d11_scaler_destroy(priv->scaler);
        priv->scaler = NULL;
    }
    if (priv->wgc) {
        souris_wgc_session_destroy(priv->wgc);
        priv->wgc = NULL;
    }

    priv->dxgi = dxgi;
    priv->using_wgc = false;
    priv->width = dxgi_w;
    priv->height = dxgi_h;
    priv->d3d_device = (ID3D11Device*)souris_dxgi_session_get_device(dxgi);
    priv->d3d_context = (ID3D11DeviceContext*)souris_dxgi_session_get_context(dxgi);
    if (priv->d3d_device && priv->d3d_context) {
        priv->scaler = souris_d3d11_scaler_create(priv->d3d_device, priv->d3d_context);
        if (priv->scaler)
            souris_d3d11_scaler_set_color_range(priv->scaler, priv->params.full_range);
        gsr_video_encoder_d3d11_set_capture_device(priv->d3d_device, priv->d3d_context);
        (void)platform_process_set_gpu_priority_high();
    }
    souris_dxgi_session_set_target_fps(priv->dxgi, priv->params.fps);
    souris_dxgi_session_set_cursor_enabled(priv->dxgi, priv->params.record_cursor);
    gsr_log(GSR_LOG_LEVEL_WARNING, "gsr_capture_win: WGC produced no initial frames; fell back to DXGI desktop duplication");
}

static int gsr_capture_win_start(gsr_capture *cap, gsr_capture_metadata *capture_metadata) {
    gsr_capture_win_priv *priv = (gsr_capture_win_priv*)cap->priv;
    priv->width = 0;
    priv->height = 0;
    priv->using_wgc = false;
    priv->pending_damage = true;
    priv->has_last_hash = false;
    priv->last_hash = 0;
    priv->last_wgc_frame_id = 0;
    priv->pending_tex = NULL;
    priv->frames_captured = 0;
    priv->frames_damaged = 0;
    priv->scaler_time_ns = 0;
    priv->wgc_start_time = platform_clock_get_monotonic_seconds();
    priv->wgc_fallback_attempted = false;
    platform_process_boost_capture_priority();
    priv->mmcss_registered = platform_thread_begin_mmcss("Video", &priv->mmcss);

    if (priv->params.use_picker) {
        if (souris_wgc_is_supported() != 0) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_capture_win: screen/window picker requires Windows Graphics Capture, which is not supported on this system");
            return -1;
        }

        int picker_result = SOURIS_WGC_PICKER_RESULT_FAILED;
        priv->wgc = souris_wgc_session_create_from_picker_ex(priv->params.owner_hwnd, &priv->width, &priv->height, &picker_result);
        if (!priv->wgc) {
            /* Never fall back to DXGI monitor capture here: the user asked for a
               specific screen/window through the picker and either canceled or
               the picker failed, so starting a random monitor would be wrong. */
            if (picker_result == SOURIS_WGC_PICKER_RESULT_CANCELED)
                gsr_log(GSR_LOG_LEVEL_INFO, "gsr_capture_win: screen/window picker canceled by the user");
            else if (picker_result == SOURIS_WGC_PICKER_RESULT_TIMEOUT)
                gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_capture_win: screen/window picker timed out");
            else
                gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_capture_win: screen/window picker failed to create a capture session");
            return -1;
        }

        souris_wgc_session_set_cursor_enabled(priv->wgc, priv->params.record_cursor);
        souris_wgc_session_start(priv->wgc);
        priv->using_wgc = true;
        priv->d3d_device = (ID3D11Device*)souris_wgc_session_get_device(priv->wgc);
        priv->d3d_context = (ID3D11DeviceContext*)souris_wgc_session_get_context(priv->wgc);
        gsr_log(GSR_LOG_LEVEL_INFO, "gsr_capture_win: started WGC capture from picker (%dx%d)",
                priv->width, priv->height);
    }

    if (!priv->params.use_picker && priv->params.backend == SOURIS_WIN_CAPTURE_WGC && souris_wgc_is_supported() == 0) {
        priv->wgc = souris_wgc_session_create(priv->params.hwnd, priv->params.monitor_index, &priv->width, &priv->height);
        if (priv->wgc) {
            souris_wgc_session_set_cursor_enabled(priv->wgc, priv->params.record_cursor);
            souris_wgc_session_start(priv->wgc);
            priv->using_wgc = true;
            priv->d3d_device = (ID3D11Device*)souris_wgc_session_get_device(priv->wgc);
            priv->d3d_context = (ID3D11DeviceContext*)souris_wgc_session_get_context(priv->wgc);
            gsr_log(GSR_LOG_LEVEL_INFO, "gsr_capture_win: started WGC capture (%dx%d, hwnd=%llu, monitor=%d)",
                    priv->width, priv->height, priv->params.hwnd, priv->params.monitor_index);
        }
    }

    if (!priv->wgc) {
        /* Fallback to DXGI for monitors */
        if (priv->params.hwnd != 0) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_capture_win: window capture requires WGC which failed to initialize");
            return -1;
        }
        priv->dxgi = souris_dxgi_session_create(priv->params.monitor_index, &priv->width, &priv->height);
        if (!priv->dxgi) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_capture_win: both WGC and DXGI capture failed to start");
            return -1;
        }
        priv->using_wgc = false;
        priv->d3d_device = (ID3D11Device*)souris_dxgi_session_get_device(priv->dxgi);
        priv->d3d_context = (ID3D11DeviceContext*)souris_dxgi_session_get_context(priv->dxgi);
        souris_dxgi_session_set_target_fps(priv->dxgi, priv->params.fps);
        souris_dxgi_session_set_cursor_enabled(priv->dxgi, priv->params.record_cursor);
        gsr_log(GSR_LOG_LEVEL_INFO, "gsr_capture_win: started DXGI desktop duplication (%dx%d, monitor=%d)",
                priv->width, priv->height, priv->params.monitor_index);
    }

    if (priv->d3d_device && priv->d3d_context) {
        priv->scaler = souris_d3d11_scaler_create(priv->d3d_device, priv->d3d_context);
        if (priv->scaler)
            souris_d3d11_scaler_set_color_range(priv->scaler, priv->params.full_range);
        /* Let the encoder wrap this exact device for GPU->GPU frame copies. */
        gsr_video_encoder_d3d11_set_capture_device(priv->d3d_device, priv->d3d_context);
        if (platform_process_set_gpu_priority_high()) {
            gsr_log(GSR_LOG_LEVEL_INFO, "gsr_capture_win: elevated WDDM GPU scheduling priority (HIGH)");
        }
    }
    if (priv->using_wgc && priv->wgc) {
        souris_wgc_session_set_min_update_interval(priv->wgc, priv->params.fps);
        souris_wgc_session_set_cursor_enabled(priv->wgc, priv->params.record_cursor);
    }

    priv->has_region = false;
    priv->crop_x = 0;
    priv->crop_y = 0;
    priv->crop_w = priv->width;
    priv->crop_h = priv->height;
    if (priv->params.region_size.x > 0 && priv->params.region_size.y > 0 && priv->width > 0 && priv->height > 0) {
        int rx = priv->params.region_pos.x < 0 ? 0 : priv->params.region_pos.x;
        int ry = priv->params.region_pos.y < 0 ? 0 : priv->params.region_pos.y;
        if (rx >= priv->width) rx = 0;
        if (ry >= priv->height) ry = 0;
        int rw = priv->params.region_size.x;
        int rh = priv->params.region_size.y;
        if (rx + rw > priv->width) rw = priv->width - rx;
        if (ry + rh > priv->height) rh = priv->height - ry;
        if (rw > 0 && rh > 0) {
            priv->has_region = true;
            priv->crop_x = rx;
            priv->crop_y = ry;
            priv->crop_w = rw;
            priv->crop_h = rh;
            gsr_log(GSR_LOG_LEVEL_INFO, "gsr_capture_win: region crop enabled (%dx%d+%d+%d)", rw, rh, rx, ry);
        }
    }

    const vec2i native_size = {
        priv->has_region ? priv->crop_w : priv->width,
        priv->has_region ? priv->crop_h : priv->height
    };
    /* -s must be applied by the Windows scaler. Recording the native size was
       the root cause of 1080p output even though the child command line said
       -s 1280x720. WGC content-size changes later must not overwrite this. */
    const vec2i requested_size = priv->params.output_resolution;
    vec2i output_size = requested_size;
    /* Height presets (-s 720p) use x=16384 as "fit while keeping aspect".
       Resolve it against the native/region size so the Windows scaler never
       emits a 16384-wide frame. */
    if (requested_size.x == 16384 && requested_size.y > 0 && native_size.y > 0) {
        output_size.x = (native_size.x * requested_size.y + native_size.y / 2) / native_size.y;
        output_size.x = (output_size.x + 1) & ~1;
    }
    const bool has_requested_size = output_size.x > 0 && output_size.y > 0;
    capture_metadata->video_size = has_requested_size ? output_size : native_size;
    capture_metadata->recording_size = capture_metadata->video_size;
    cap->started = true;
    return 0;
}

static int gsr_capture_win_capture(gsr_capture *cap, gsr_capture_metadata *capture_metadata, gsr_color_conversion *color_conversion) {
    (void)color_conversion;
    gsr_capture_win_priv *priv = (gsr_capture_win_priv*)cap->priv;
    ID3D11Texture2D *raw_tex = NULL;

    if (priv->pending_tex) {
        raw_tex = priv->pending_tex;
        priv->pending_tex = NULL;
    } else if (priv->using_wgc && priv->wgc) {
        raw_tex = (ID3D11Texture2D*)souris_wgc_session_acquire(priv->wgc);
        if (!raw_tex) {
            return 1; /* No frame available yet */
        }
    } else if (priv->dxgi) {
        raw_tex = (ID3D11Texture2D*)souris_dxgi_session_acquire(priv->dxgi, -1);
        if (!raw_tex) {
            return 1; /* Timeout / no new frame */
        }
    } else {
        return -1;
    }

    /* WGC content size changes when a captured window/monitor is resized. */
    if (priv->using_wgc && priv->wgc) {
        int content_w = 0;
        int content_h = 0;
        souris_wgc_session_get_content_size(priv->wgc, &content_w, &content_h);
        if (content_w > 0 && content_h > 0 && (content_w != priv->width || content_h != priv->height)) {
            priv->width = content_w;
            priv->height = content_h;
            if (priv->has_region) {
                if (priv->crop_x < 0) priv->crop_x = 0;
                if (priv->crop_y < 0) priv->crop_y = 0;
                if (priv->crop_x >= priv->width) priv->crop_x = 0;
                if (priv->crop_y >= priv->height) priv->crop_y = 0;
                if (priv->crop_w > priv->width - priv->crop_x) priv->crop_w = priv->width - priv->crop_x;
                if (priv->crop_h > priv->height - priv->crop_y) priv->crop_h = priv->height - priv->crop_y;
                if (priv->crop_w <= 0) priv->crop_w = priv->width;
                if (priv->crop_h <= 0) priv->crop_h = priv->height;
            } else {
                priv->crop_w = priv->width;
                priv->crop_h = priv->height;
            }
            gsr_log(GSR_LOG_LEVEL_INFO, "gsr_capture_win: capture content resized to %dx%d", priv->width, priv->height);
        }
    }

    int base_w = priv->has_region ? priv->crop_w : priv->width;
    int base_h = priv->has_region ? priv->crop_h : priv->height;
    int dst_w = (capture_metadata && capture_metadata->recording_size.x > 0) ? capture_metadata->recording_size.x : base_w;
    int dst_h = (capture_metadata && capture_metadata->recording_size.y > 0) ? capture_metadata->recording_size.y : base_h;

    ID3D11Texture2D *src_for_scaler = raw_tex;
    if (priv->has_region && priv->d3d_device && priv->d3d_context) {
        D3D11_TEXTURE2D_DESC raw_desc;
        raw_tex->GetDesc(&raw_desc);
        if (!priv->crop_tex || priv->crop_fmt != raw_desc.Format) {
            if (priv->crop_tex) {
                priv->crop_tex->Release();
                priv->crop_tex = NULL;
            }
            D3D11_TEXTURE2D_DESC cd = {};
            cd.Width = (UINT)priv->crop_w;
            cd.Height = (UINT)priv->crop_h;
            cd.MipLevels = 1;
            cd.ArraySize = 1;
            cd.Format = raw_desc.Format;
            cd.SampleDesc.Count = 1;
            cd.SampleDesc.Quality = 0;
            cd.Usage = D3D11_USAGE_DEFAULT;
            cd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            if (SUCCEEDED(priv->d3d_device->CreateTexture2D(&cd, NULL, &priv->crop_tex))) {
                priv->crop_fmt = raw_desc.Format;
            }
        }
        if (priv->crop_tex) {
            UINT rx = (UINT)(priv->crop_x < (int)raw_desc.Width ? priv->crop_x : 0);
            UINT ry = (UINT)(priv->crop_y < (int)raw_desc.Height ? priv->crop_y : 0);
            UINT rw = (UINT)priv->crop_w;
            UINT rh = (UINT)priv->crop_h;
            if (rx + rw > raw_desc.Width) rw = raw_desc.Width - rx;
            if (ry + rh > raw_desc.Height) rh = raw_desc.Height - ry;
            if (rw > 0 && rh > 0) {
                D3D11_BOX src_box = { rx, ry, 0, rx + rw, ry + rh, 1 };
                priv->d3d_context->CopySubresourceRegion(priv->crop_tex, 0, 0, 0, 0, raw_tex, 0, &src_box);
                src_for_scaler = priv->crop_tex;
            }
        }
    }

    ID3D11Texture2D *out_tex = src_for_scaler;
    if (priv->scaler) {
        const double scaler_start = platform_clock_get_monotonic_seconds();
        ID3D11Texture2D *scaled = souris_d3d11_scaler_process(
            priv->scaler, src_for_scaler, dst_w, dst_h,
            (souris_scaler_mode_t)priv->params.scaler_mode, priv->params.cas_sharpness,
            priv->params.ten_bit ? SOURIS_D3D11_OUTPUT_P010 : SOURIS_D3D11_OUTPUT_NV12);
        priv->scaler_time_ns = (uint64_t)((platform_clock_get_monotonic_seconds() - scaler_start) * 1e9);
        if (scaled) {
            out_tex = scaled;
        }
    }

    gsr_video_encoder_d3d11_submit_texture(priv->d3d_device, priv->d3d_context, out_tex);
    if (out_tex) {
        D3D11_TEXTURE2D_DESC out_desc;
        out_tex->GetDesc(&out_desc);
        priv->output_width = (int)out_desc.Width;
        priv->output_height = (int)out_desc.Height;
    }
    ++priv->frames_captured;
    if (priv->pending_damage)
        ++priv->frames_damaged;

    if (priv->using_wgc) {
        souris_wgc_texture_release(raw_tex);
    }
    return 0;
}

/* Fingerprint the newest WGC frame. WGC has no dirty-rect API, so a 64x40
   downscale hash is the cheapest reliable "did anything change" signal. */
static bool gsr_capture_win_hash_damage(gsr_capture_win_priv *priv, ID3D11Texture2D *tex) {
    if (!priv->scaler || !tex)
        return true;
    uint64_t hash = 0;
    if (!souris_d3d11_scaler_hash_texture(priv->scaler, tex, &hash))
        return true; /* cannot fingerprint: assume damaged */
    ++priv->fingerprint_readbacks;
    const bool damaged = !priv->has_last_hash || hash != priv->last_hash;
    priv->last_hash = hash;
    priv->has_last_hash = true;
    return damaged;
}

static bool gsr_capture_win_is_damaged(gsr_capture *cap) {
    gsr_capture_win_priv *priv = (gsr_capture_win_priv*)cap->priv;
    if (priv->pending_damage)
        return true;

    if (priv->using_wgc && priv->wgc) {
        const uint64_t frame_id = souris_wgc_session_frame_id(priv->wgc);
        if (frame_id == priv->last_wgc_frame_id) {
            if (priv->frames_captured == 0 && !priv->wgc_fallback_attempted &&
                !priv->params.use_picker && priv->params.hwnd == 0 &&
                (platform_clock_get_monotonic_seconds() - priv->wgc_start_time) >= 2.5) {
                gsr_capture_win_try_dxgi_fallback(priv);
                if (priv->dxgi) {
                    ID3D11Texture2D *tex = (ID3D11Texture2D*)souris_dxgi_session_acquire(priv->dxgi, 0);
                    if (tex) {
                        priv->pending_tex = tex;
                        priv->pending_damage = true;
                        return true;
                    }
                }
            }
            return false;
        }
        priv->last_wgc_frame_id = frame_id;

        /* Normal CFR/VFR recording re-encodes every frame, so a new WGC frame
           is damage by definition. The 64x40 fingerprint is only needed for
           -fm content, where it avoids encoding a static desktop. */
        if (!priv->params.content_mode) {
            priv->pending_damage = true;
            return true;
        }

        ID3D11Texture2D *tex = (ID3D11Texture2D*)souris_wgc_session_acquire(priv->wgc);
        if (!tex)
            return false;
        priv->pending_damage = gsr_capture_win_hash_damage(priv, tex);
        souris_wgc_texture_release(tex);
        return priv->pending_damage;
    }

    if (priv->dxgi) {
        ID3D11Texture2D *tex = (ID3D11Texture2D*)souris_dxgi_session_acquire(priv->dxgi, 0);
        if (!tex)
            return false;
        /* Keep the already-copied DXGI frame for the capture call. */
        priv->pending_tex = tex;
        priv->pending_damage = true;
        return true;
    }
    return true;
}

static void gsr_capture_win_clear_damage(gsr_capture *cap) {
    gsr_capture_win_priv *priv = (gsr_capture_win_priv*)cap->priv;
    priv->pending_damage = false;
}

bool souris_win_capture_get_stats(gsr_capture *cap, souris_win_capture_stats *out_stats) {
    if (!cap || !out_stats)
        return false;
    gsr_capture_win_priv *priv = (gsr_capture_win_priv*)cap->priv;
    if (!priv)
        return false;
    out_stats->frames_captured = priv->frames_captured;
    out_stats->frames_damaged = priv->frames_damaged;
    out_stats->scaler_time_ns = priv->scaler_time_ns;
    out_stats->fingerprint_readbacks = priv->fingerprint_readbacks;
    out_stats->output_width = priv->output_width;
    out_stats->output_height = priv->output_height;
    out_stats->using_wgc = priv->using_wgc;
    out_stats->zero_copy_hint = priv->d3d_device != NULL;
    return true;
}

static bool gsr_capture_win_should_stop(gsr_capture *cap, bool *err) {
    gsr_capture_win_priv *priv = (gsr_capture_win_priv*)cap->priv;
    if (priv->params.hwnd != 0) {
        if (!IsWindow((HWND)priv->params.hwnd)) {
            gsr_log(GSR_LOG_LEVEL_INFO, "gsr_capture_win: target window closed, stopping capture");
            if (err) *err = false;
            return true;
        }
    }
    return false;
}

static void gsr_capture_win_destroy(gsr_capture *cap) {
    if (!cap) return;
    gsr_video_encoder_d3d11_submit_texture(NULL, NULL, NULL);
    gsr_capture_win_priv *priv = (gsr_capture_win_priv*)cap->priv;
    if (priv) {
        gsr_video_encoder_d3d11_set_capture_device(NULL, NULL);
        if (priv->mmcss_registered) {
            platform_thread_end_mmcss(&priv->mmcss);
            priv->mmcss_registered = false;
        }
        priv->pending_tex = NULL;
        if (priv->crop_tex) {
            priv->crop_tex->Release();
            priv->crop_tex = NULL;
        }
        if (priv->scaler) {
            souris_d3d11_scaler_destroy(priv->scaler);
            priv->scaler = NULL;
        }
        if (priv->wgc) {
            souris_wgc_session_destroy(priv->wgc);
            priv->wgc = NULL;
        }
        if (priv->dxgi) {
            souris_dxgi_session_destroy(priv->dxgi);
            priv->dxgi = NULL;
        }
        free(priv);
    }
    free(cap);
}

gsr_capture* gsr_capture_win_create(const souris_win_capture_params *params) {
    if (!params) return NULL;
    gsr_capture *cap = (gsr_capture*)calloc(1, sizeof(gsr_capture));
    if (!cap) return NULL;

    gsr_capture_win_priv *priv = (gsr_capture_win_priv*)calloc(1, sizeof(gsr_capture_win_priv));
    if (!priv) {
        free(cap);
        return NULL;
    }

    priv->params = *params;
    cap->priv = priv;
    cap->start = gsr_capture_win_start;
    cap->capture = gsr_capture_win_capture;
    cap->should_stop = gsr_capture_win_should_stop;
    cap->is_damaged = gsr_capture_win_is_damaged;
    cap->clear_damage = gsr_capture_win_clear_damage;
    cap->destroy = gsr_capture_win_destroy;
    return cap;
}

} // extern "C"

#endif // _WIN32

