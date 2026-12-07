/* SourisGSR — Windows 11 D3D11 Hardware Video Encoder
   Copyright (C) 2026 SourisGSR Contributors
   License: GPL-3.0-only
*/

#include "../../../include/encoder/video/d3d11.h"
#include "../../../include/log.h"
#include <stddef.h>

#ifdef _WIN32

#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include <d3d11_4.h>
#include <dxgi.h>
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
#include <libavutil/pixfmt.h>

#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>

typedef struct {
    gsr_video_encoder_d3d11_params params;
    AVBufferRef *hw_device_ctx;
    AVBufferRef *hw_frames_ctx;
    bool use_hw_frames;
    bool full_range;
    bool hw_lock_initialized;
    CRITICAL_SECTION hw_lock;

    ID3D11Texture2D *staging_tex;
    int staging_w;
    int staging_h;
    DXGI_FORMAT staging_fmt;

    ID3D11Texture2D *upload_tex;
    int upload_w;
    int upload_h;
} gsr_video_encoder_d3d11;

/* Global handoff slot between win_capture (capture thread) and d3d11 encoder */
static CRITICAL_SECTION g_d3d11_handoff_lock;
static INIT_ONCE g_d3d11_handoff_once = INIT_ONCE_STATIC_INIT;
static ID3D11Device *g_submitted_device = NULL;
static ID3D11DeviceContext *g_submitted_context = NULL;
static ID3D11Texture2D *g_submitted_texture = NULL;
/* The capture device is registered before the encoder is created so the
   AVHWDeviceContext can wrap the exact same ID3D11Device and all texture
   copies stay on the GPU. */
static ID3D11Device *g_capture_device = NULL;
static ID3D11DeviceContext *g_capture_context = NULL;

/* Diagnostics for the headless zero-copy test and verbose logs. */
static atomic_uint_fast64_t g_zero_copy_copies;
static atomic_uint_fast64_t g_staging_copies;

static BOOL CALLBACK init_handoff_lock_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    InitializeCriticalSection(&g_d3d11_handoff_lock);
    return TRUE;
}

static void lock_hw_device(void *lock_ctx) {
    EnterCriticalSection((CRITICAL_SECTION*)lock_ctx);
}

static void unlock_hw_device(void *lock_ctx) {
    LeaveCriticalSection((CRITICAL_SECTION*)lock_ctx);
}

void gsr_video_encoder_d3d11_set_capture_device(void *d3d_device, void *d3d_context) {
    InitOnceExecuteOnce(&g_d3d11_handoff_once, init_handoff_lock_cb, NULL, NULL);
    EnterCriticalSection(&g_d3d11_handoff_lock);
    /* Non-owning: the capture session owns these objects and clears them in
       its destroy path. The encoder AddRef's them into AVHWDeviceContext. */
    g_capture_device = (ID3D11Device*)d3d_device;
    g_capture_context = (ID3D11DeviceContext*)d3d_context;
    LeaveCriticalSection(&g_d3d11_handoff_lock);
}

void gsr_video_encoder_d3d11_submit_texture(void *d3d_device, void *d3d_context, void *d3d_texture) {
    InitOnceExecuteOnce(&g_d3d11_handoff_once, init_handoff_lock_cb, NULL, NULL);
    EnterCriticalSection(&g_d3d11_handoff_lock);

    if (g_submitted_texture) {
        ID3D11Texture2D_Release(g_submitted_texture);
        g_submitted_texture = NULL;
    }
    if (g_submitted_context) {
        ID3D11DeviceContext_Release(g_submitted_context);
        g_submitted_context = NULL;
    }
    if (g_submitted_device) {
        ID3D11Device_Release(g_submitted_device);
        g_submitted_device = NULL;
    }

    if (d3d_texture) {
        g_submitted_texture = (ID3D11Texture2D*)d3d_texture;
        ID3D11Texture2D_AddRef(g_submitted_texture);
    }
    if (d3d_context) {
        g_submitted_context = (ID3D11DeviceContext*)d3d_context;
        ID3D11DeviceContext_AddRef(g_submitted_context);
    }
    if (d3d_device) {
        g_submitted_device = (ID3D11Device*)d3d_device;
        ID3D11Device_AddRef(g_submitted_device);
    }

    LeaveCriticalSection(&g_d3d11_handoff_lock);
}

static bool encoder_is_software_fallback(const char *ffmpeg_name) {
    if (!ffmpeg_name)
        return true;
    return strcmp(ffmpeg_name, "libx264") == 0 || strcmp(ffmpeg_name, "libx265") == 0 ||
           strcmp(ffmpeg_name, "libvpx") == 0 || strcmp(ffmpeg_name, "libvpx-vp9") == 0 ||
           strcmp(ffmpeg_name, "libsvtav1") == 0 || strcmp(ffmpeg_name, "vp8") == 0 ||
           strcmp(ffmpeg_name, "vp9") == 0 || strcmp(ffmpeg_name, "h264_software") == 0 ||
           strcmp(ffmpeg_name, "cpu") == 0;
}

static bool is_software_codec_name(const char *codec_name) {
    if (!codec_name)
        return false;
    return strcmp(codec_name, "h264_software") == 0 || strcmp(codec_name, "cpu") == 0 ||
           strcmp(codec_name, "libx264") == 0 || strcmp(codec_name, "libx265") == 0 ||
           strcmp(codec_name, "libvpx") == 0 || strcmp(codec_name, "libvpx-vp9") == 0 ||
           strcmp(codec_name, "libsvtav1") == 0 || strcmp(codec_name, "vp8") == 0 ||
           strcmp(codec_name, "vp9") == 0;
}

static bool is_vpx_codec_name(const char *codec_name) {
    if (!codec_name)
        return false;
    return strcmp(codec_name, "vp8") == 0 || strcmp(codec_name, "libvpx") == 0 ||
           strcmp(codec_name, "vp9") == 0 || strcmp(codec_name, "libvpx-vp9") == 0;
}

static bool create_capture_hw_device(gsr_video_encoder_d3d11 *self, ID3D11Device **out_device, ID3D11DeviceContext **out_context) {
    *out_device = NULL;
    *out_context = NULL;

    InitOnceExecuteOnce(&g_d3d11_handoff_once, init_handoff_lock_cb, NULL, NULL);
    EnterCriticalSection(&g_d3d11_handoff_lock);
    ID3D11Device *device = g_capture_device;
    ID3D11DeviceContext *context = g_capture_context;
    LeaveCriticalSection(&g_d3d11_handoff_lock);

    if (!device || !context)
        return false;

    /* Belt-and-suspenders: ensure the D3D11 immediate context is protected for
       cross-thread capture/scaler/encoder use even if the caller did not set it. */
    static const GUID sgsr_IID_ID3D11Multithread = {
        0x9B7E4E00, 0x342C, 0x4106, { 0xA1, 0x9F, 0x4F, 0x27, 0x04, 0xF6, 0x89, 0xF0 }
    };
    ID3D11Multithread *multithread = NULL;
    if (SUCCEEDED(ID3D11Device_QueryInterface(device, &sgsr_IID_ID3D11Multithread, (void**)&multithread)) && multithread) {
        ID3D11Multithread_SetMultithreadProtected(multithread, TRUE);
        ID3D11Multithread_Release(multithread);
    }

    InitializeCriticalSection(&self->hw_lock);
    self->hw_lock_initialized = true;
    self->hw_device_ctx = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
    if (!self->hw_device_ctx) {
        DeleteCriticalSection(&self->hw_lock);
        self->hw_lock_initialized = false;
        return false;
    }

    AVHWDeviceContext *device_ctx = (AVHWDeviceContext*)self->hw_device_ctx->data;
    AVD3D11VADeviceContext *hwctx = (AVD3D11VADeviceContext*)device_ctx->hwctx;
    /* Wrap the capture device instead of letting FFmpeg create its own.
       The AVHWDeviceContext owns these references and releases them in its
       uninit callback. */
    hwctx->device = device;
    ID3D11Device_AddRef(device);
    hwctx->device_context = context;
    ID3D11DeviceContext_AddRef(context);
    hwctx->lock = lock_hw_device;
    hwctx->unlock = unlock_hw_device;
    hwctx->lock_ctx = &self->hw_lock;
    hwctx->BindFlags = D3D11_BIND_RENDER_TARGET;
    hwctx->MiscFlags = 0;

    if (av_hwdevice_ctx_init(self->hw_device_ctx) < 0) {
        av_buffer_unref(&self->hw_device_ctx);
        DeleteCriticalSection(&self->hw_lock);
        self->hw_lock_initialized = false;
        return false;
    }

    *out_device = device;
    *out_context = context;
    return true;
}

static bool gsr_video_encoder_d3d11_start(gsr_video_encoder *encoder, AVCodecContext *video_codec_context, AVFrame *frame) {
    gsr_video_encoder_d3d11 *self = (gsr_video_encoder_d3d11*)encoder->priv;

    video_codec_context->width = FFALIGN(video_codec_context->width, 2);
    video_codec_context->height = FFALIGN(video_codec_context->height, 2);
    frame->width = video_codec_context->width;
    frame->height = video_codec_context->height;

    const char *requested_codec = self->params.codec_name ? self->params.codec_name : "h264";
    const bool is_vpx = is_vpx_codec_name(requested_codec);
    const bool force_software = is_software_codec_name(requested_codec);
    const char *mapped_encoder = souris_win_ffmpeg_encoder_name(self->params.encoder_backend, requested_codec);
    /* Prefer the codec that was actually selected for this AVCodecContext.
       This keeps the D3D11/software decision in sync with the recorder (for
       example vp9 -> vp9_qsv on Intel, vp9 -> libvpx-vp9 everywhere else). */
    const char *actual_encoder = (video_codec_context->codec && video_codec_context->codec->name)
        ? video_codec_context->codec->name : NULL;
    const char *ffmpeg_enc = actual_encoder ? actual_encoder : mapped_encoder;
    /* "cpu" is a pseudo-codec used by the software fallback path; it is not
       understood by the FFmpeg name mapper. */
    if (force_software && strcmp(requested_codec, "cpu") == 0)
        ffmpeg_enc = "libx264";
    const bool is_sw = encoder_is_software_fallback(ffmpeg_enc);
    self->use_hw_frames = false;
    self->full_range = video_codec_context->color_range == AVCOL_RANGE_JPEG;

    if (!is_sw) {
        ID3D11Device *capture_device = NULL;
        ID3D11DeviceContext *capture_context = NULL;
        bool created_from_capture = create_capture_hw_device(self, &capture_device, &capture_context);
        (void)capture_device;
        (void)capture_context;
        if (!created_from_capture) {
            int err = av_hwdevice_ctx_create(&self->hw_device_ctx, AV_HWDEVICE_TYPE_D3D11VA, NULL, NULL, 0);
            if (err < 0 || !self->hw_device_ctx) {
                gsr_log(GSR_LOG_LEVEL_WARNING, "d3d11_encoder: AV_HWDEVICE_TYPE_D3D11VA unavailable for %s, falling back to NV12 CPU frame", ffmpeg_enc);
            }
        }

        if (self->hw_device_ctx) {
            self->hw_frames_ctx = av_hwframe_ctx_alloc(self->hw_device_ctx);
            if (self->hw_frames_ctx) {
                AVHWFramesContext *frames_ctx = (AVHWFramesContext*)self->hw_frames_ctx->data;
                frames_ctx->format = AV_PIX_FMT_D3D11;
                frames_ctx->sw_format = (self->params.color_depth == GSR_COLOR_DEPTH_10_BITS) ? AV_PIX_FMT_P010 : AV_PIX_FMT_NV12;
                frames_ctx->width = video_codec_context->width;
                frames_ctx->height = video_codec_context->height;
                /* Keep individual textures: FFmpeg's fixed-size D3D11VA pool
                   is an array texture, which NV12 rejects on some drivers
                   (E_INVALIDARG). The recorder still removes AVFrame
                   allocation churn with its own capture->encoder ring. */
                frames_ctx->initial_pool_size = 0;

                AVD3D11VAFramesContext *frames_hwctx = (AVD3D11VAFramesContext*)frames_ctx->hwctx;
                frames_hwctx->BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
                frames_hwctx->MiscFlags = 0;

                if (av_hwframe_ctx_init(self->hw_frames_ctx) >= 0) {
                    /* Pre-warm FFmpeg's AVBufferPool with 12 individual ArraySize=1
                       textures so steady-state capture/encode reuses textures
                       without per-frame CreateTexture2D or NVENC registration churn. */
                    enum { SOURIS_D3D11_PREWARM_FRAMES = 12 };
                    AVFrame *warm_frames[SOURIS_D3D11_PREWARM_FRAMES] = {0};
                    for (int wi = 0; wi < SOURIS_D3D11_PREWARM_FRAMES; ++wi) {
                        warm_frames[wi] = av_frame_alloc();
                        if (!warm_frames[wi] || av_hwframe_get_buffer(self->hw_frames_ctx, warm_frames[wi], 0) < 0)
                            break;
                    }
                    for (int wi = 0; wi < SOURIS_D3D11_PREWARM_FRAMES; ++wi) {
                        if (warm_frames[wi])
                            av_frame_free(&warm_frames[wi]);
                    }

                    video_codec_context->pix_fmt = AV_PIX_FMT_D3D11;
                    video_codec_context->hw_frames_ctx = av_buffer_ref(self->hw_frames_ctx);
                    frame->format = AV_PIX_FMT_D3D11;
                    self->use_hw_frames = true;
                    gsr_log(GSR_LOG_LEVEL_INFO, "d3d11_encoder: initialized zero-copy AV_PIX_FMT_D3D11 (%s, %dx%d, %s)",
                            ffmpeg_enc, video_codec_context->width, video_codec_context->height,
                            created_from_capture ? "capture device" : "separate device");
                    return true;
                }
                av_buffer_unref(&self->hw_frames_ctx);
            }
            av_buffer_unref(&self->hw_device_ctx);
        }
        if (created_from_capture) {
            DeleteCriticalSection(&self->hw_lock);
            self->hw_lock_initialized = false;
        }
    }

    /* Software or CPU-backed fallback (YUV420P / NV12 / YUV444P). A HW pixel
       format left over from encoder selection must be replaced with a
       CPU-readable one. libvpx only accepts planar YUV420P, not NV12. */
    if (is_vpx) {
        video_codec_context->pix_fmt = AV_PIX_FMT_YUV420P;
    } else if (video_codec_context->pix_fmt == AV_PIX_FMT_NONE ||
        video_codec_context->pix_fmt == AV_PIX_FMT_D3D11 ||
        video_codec_context->pix_fmt == AV_PIX_FMT_CUDA ||
        video_codec_context->pix_fmt == AV_PIX_FMT_VAAPI) {
        video_codec_context->pix_fmt = self->params.yuv444 ? AV_PIX_FMT_YUV444P : AV_PIX_FMT_NV12;
    }
    frame->format = video_codec_context->pix_fmt;
    if (av_frame_get_buffer(frame, 4) < 0) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "d3d11_encoder: av_frame_get_buffer failed");
        return false;
    }
    return true;
}

static inline uint8_t clamp_u8(int v) {
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

static bool ensure_staging_tex(ID3D11Device *dev, ID3D11Texture2D **tex,
                               int *cached_w, int *cached_h, DXGI_FORMAT *cached_fmt,
                               int w, int h, DXGI_FORMAT fmt, UINT cpu_access) {
    if (*tex && *cached_w == w && *cached_h == h && (!cached_fmt || *cached_fmt == fmt))
        return true;

    if (*tex) {
        ID3D11Texture2D_Release(*tex);
        *tex = NULL;
    }

    D3D11_TEXTURE2D_DESC st;
    memset(&st, 0, sizeof(st));
    st.Width = (UINT)w;
    st.Height = (UINT)h;
    st.MipLevels = 1;
    st.ArraySize = 1;
    st.Format = fmt;
    st.SampleDesc.Count = 1;
    st.SampleDesc.Quality = 0;
    st.Usage = D3D11_USAGE_STAGING;
    st.BindFlags = 0;
    st.CPUAccessFlags = cpu_access;
    st.MiscFlags = 0;

    if (FAILED(ID3D11Device_CreateTexture2D(dev, &st, NULL, tex)))
        return false;

    *cached_w = w;
    *cached_h = h;
    if (cached_fmt)
        *cached_fmt = fmt;
    return true;
}

static void convert_bgra8_to_yuv(const uint8_t *src, int src_pitch,
                                 uint8_t *dst_y, int dst_y_pitch,
                                 uint8_t *dst_u_or_uv, int dst_uv_pitch,
                                 uint8_t *dst_v, int dst_v_pitch,
                                 int w, int h, bool is_nv12, bool swap_rb, bool full_range) {
    const int r_idx = swap_rb ? 0 : 2;
    const int g_idx = 1;
    const int b_idx = swap_rb ? 2 : 0;
    /* BT.601: full range uses 77/150/29 and +/-128 chroma; limited range uses
       66/129/25 plus 16, the values Windows/FFmpeg expect for mpeg range. */
    const int y_r = full_range ? 77 : 66;
    const int y_g = full_range ? 150 : 129;
    const int y_b = full_range ? 29 : 25;
    const int y_offset = full_range ? 0 : 16;
    const int u_r = full_range ? -43 : -38;
    const int u_g = full_range ? -85 : -74;
    const int u_b = full_range ? 128 : 112;
    const int v_r = full_range ? 128 : 112;
    const int v_g = full_range ? -107 : -94;
    const int v_b = full_range ? -21 : -18;

    for (int y = 0; y < h; ++y) {
        const uint8_t *srow = src + (size_t)y * src_pitch;
        uint8_t *yrow = dst_y + (size_t)y * dst_y_pitch;
        for (int x = 0; x < w; ++x) {
            const uint8_t *px = srow + (size_t)x * 4;
            const int r = px[r_idx];
            const int g = px[g_idx];
            const int b = px[b_idx];
            yrow[x] = clamp_u8(((y_r * r + y_g * g + y_b * b + 128) >> 8) + y_offset);
        }
    }

    for (int y = 0; y + 1 < h; y += 2) {
        const uint8_t *srow0 = src + (size_t)y * src_pitch;
        const uint8_t *srow1 = src + (size_t)(y + 1) * src_pitch;
        const int cy = y / 2;
        uint8_t *uv_row = dst_u_or_uv + (size_t)cy * dst_uv_pitch;
        uint8_t *v_row = dst_v ? (dst_v + (size_t)cy * dst_v_pitch) : NULL;

        for (int x = 0; x + 1 < w; x += 2) {
            const uint8_t *p00 = srow0 + (size_t)x * 4;
            const uint8_t *p01 = p00 + 4;
            const uint8_t *p10 = srow1 + (size_t)x * 4;
            const uint8_t *p11 = p10 + 4;
            const int r = (p00[r_idx] + p01[r_idx] + p10[r_idx] + p11[r_idx] + 2) >> 2;
            const int g = (p00[g_idx] + p01[g_idx] + p10[g_idx] + p11[g_idx] + 2) >> 2;
            const int b = (p00[b_idx] + p01[b_idx] + p10[b_idx] + p11[b_idx] + 2) >> 2;
            const uint8_t u = clamp_u8(((u_r * r + u_g * g + u_b * b + 128) >> 8) + 128);
            const uint8_t v = clamp_u8(((v_r * r + v_g * g + v_b * b + 128) >> 8) + 128);
            const int cx = x / 2;
            if (is_nv12) {
                uv_row[cx * 2] = u;
                uv_row[cx * 2 + 1] = v;
            } else {
                uv_row[cx] = u;
                v_row[cx] = v;
            }
        }
    }
}

/* Testable entry point used by test-capture-win to verify full/limited range
   BGRA -> NV12 math without a GPU. */
void gsr_d3d11_bgra_to_nv12(const uint8_t *bgra, int src_pitch,
                            uint8_t *dst_y, int dst_y_pitch,
                            uint8_t *dst_uv, int dst_uv_pitch,
                            int w, int h, bool full_range) {
    convert_bgra8_to_yuv(bgra, src_pitch, dst_y, dst_y_pitch, dst_uv, dst_uv_pitch,
                         NULL, 0, w, h, true, false, full_range);
}

static void convert_bgra8_to_yuv444(const uint8_t *src, int src_pitch,
                                   uint8_t *dst_y, int dst_y_pitch,
                                   uint8_t *dst_u, int dst_u_pitch,
                                   uint8_t *dst_v, int dst_v_pitch,
                                   int w, int h, bool swap_rb) {
    const int r_idx = swap_rb ? 0 : 2;
    const int g_idx = 1;
    const int b_idx = swap_rb ? 2 : 0;

    for (int y = 0; y < h; ++y) {
        const uint8_t *srow = src + (size_t)y * src_pitch;
        uint8_t *yrow = dst_y + (size_t)y * dst_y_pitch;
        uint8_t *urow = dst_u + (size_t)y * dst_u_pitch;
        uint8_t *vrow = dst_v + (size_t)y * dst_v_pitch;
        for (int x = 0; x < w; ++x) {
            const uint8_t *px = srow + (size_t)x * 4;
            const int r = px[r_idx];
            const int g = px[g_idx];
            const int b = px[b_idx];
            yrow[x] = clamp_u8(((66 * r + 129 * g + 25 * b + 128) >> 8) + 16);
            urow[x] = clamp_u8(((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128);
            vrow[x] = clamp_u8(((112 * r - 94 * g - 18 * b + 128) >> 8) + 128);
        }
    }
}

static bool copy_texture_to_sw_nv12(gsr_video_encoder_d3d11 *self, ID3D11Device *src_dev, ID3D11DeviceContext *src_ctx,
                                    ID3D11Texture2D *src_tex, AVFrame *frame) {
    D3D11_TEXTURE2D_DESC desc;
    ID3D11Texture2D_GetDesc(src_tex, &desc);
    const bool is_nv12_src = (desc.Format == DXGI_FORMAT_NV12);
    const bool is_bgra_src = (desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM);
    const bool is_rgba_src = (desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM);
    if (!is_nv12_src && !is_bgra_src && !is_rgba_src)
        return false;

    if (!ensure_staging_tex(src_dev, &self->staging_tex, &self->staging_w, &self->staging_h, &self->staging_fmt,
                            (int)desc.Width, (int)desc.Height, desc.Format, D3D11_CPU_ACCESS_READ)) {
        return false;
    }

    ID3D11DeviceContext_CopyResource(src_ctx, (ID3D11Resource*)self->staging_tex, (ID3D11Resource*)src_tex);

    D3D11_MAPPED_SUBRESOURCE mapped;
    if (FAILED(ID3D11DeviceContext_Map(src_ctx, (ID3D11Resource*)self->staging_tex, 0, D3D11_MAP_READ, 0, &mapped)))
        return false;

    const int w = frame->width < (int)desc.Width ? frame->width : (int)desc.Width;
    const int h = frame->height < (int)desc.Height ? frame->height : (int)desc.Height;

    if (is_nv12_src) {
        const uint8_t *src_y = (const uint8_t*)mapped.pData;
        const uint8_t *src_uv = src_y + (size_t)mapped.RowPitch * desc.Height;

        if (frame->format == AV_PIX_FMT_NV12) {
            for (int y = 0; y < h; ++y)
                memcpy(frame->data[0] + (size_t)y * frame->linesize[0], src_y + (size_t)y * mapped.RowPitch, (size_t)w);
            for (int y = 0; y < h / 2; ++y)
                memcpy(frame->data[1] + (size_t)y * frame->linesize[1], src_uv + (size_t)y * mapped.RowPitch, (size_t)w);
        } else if (frame->format == AV_PIX_FMT_YUV420P) {
            for (int y = 0; y < h; ++y)
                memcpy(frame->data[0] + (size_t)y * frame->linesize[0], src_y + (size_t)y * mapped.RowPitch, (size_t)w);
            for (int y = 0; y < h / 2; ++y) {
                const uint8_t *uv_row = src_uv + (size_t)y * mapped.RowPitch;
                uint8_t *u_row = frame->data[1] + (size_t)y * frame->linesize[1];
                uint8_t *v_row = frame->data[2] + (size_t)y * frame->linesize[2];
                for (int x = 0; x < w / 2; ++x) {
                    u_row[x] = uv_row[x * 2];
                    v_row[x] = uv_row[x * 2 + 1];
                }
            }
        } else if (frame->format == AV_PIX_FMT_YUV444P) {
            for (int y = 0; y < h; ++y)
                memcpy(frame->data[0] + (size_t)y * frame->linesize[0], src_y + (size_t)y * mapped.RowPitch, (size_t)w);
            for (int y = 0; y < h; ++y) {
                const uint8_t *uv_row = src_uv + (size_t)(y / 2) * mapped.RowPitch;
                uint8_t *u_row = frame->data[1] + (size_t)y * frame->linesize[1];
                uint8_t *v_row = frame->data[2] + (size_t)y * frame->linesize[2];
                for (int x = 0; x < w; ++x) {
                    u_row[x] = uv_row[(x / 2) * 2];
                    v_row[x] = uv_row[(x / 2) * 2 + 1];
                }
            }
        }
    } else if (frame->format == AV_PIX_FMT_YUV444P) {
        convert_bgra8_to_yuv444((const uint8_t*)mapped.pData, (int)mapped.RowPitch,
                                frame->data[0], frame->linesize[0],
                                frame->data[1], frame->linesize[1],
                                frame->data[2], frame->linesize[2],
                                w, h, is_rgba_src);
    } else {
        const bool is_nv12_dst = (frame->format == AV_PIX_FMT_NV12);
        convert_bgra8_to_yuv((const uint8_t*)mapped.pData, (int)mapped.RowPitch,
                             frame->data[0], frame->linesize[0],
                             frame->data[1], frame->linesize[1],
                             is_nv12_dst ? NULL : frame->data[2], is_nv12_dst ? 0 : frame->linesize[2],
                             w, h, is_nv12_dst, is_rgba_src, self->full_range);
    }

    ID3D11DeviceContext_Unmap(src_ctx, (ID3D11Resource*)self->staging_tex, 0);
    return true;
}

static void nv12_to_rgba(const uint8_t *y_plane, int y_pitch,
                         const uint8_t *uv_plane, int uv_pitch,
                         int w, int h, uint8_t *out, int out_pitch) {
    for (int y = 0; y < h; ++y) {
        const uint8_t *y_row = y_plane + (size_t)y * y_pitch;
        const uint8_t *uv_row = uv_plane + (size_t)(y / 2) * uv_pitch;
        uint8_t *out_row = out + (size_t)y * out_pitch;
        for (int x = 0; x < w; ++x) {
            const int c = (int)y_row[x] - 16;
            const int d = (int)uv_row[(x / 2) * 2] - 128;
            const int e = (int)uv_row[(x / 2) * 2 + 1] - 128;
            const int cc = c < 0 ? 0 : c;
            const int r = (298 * cc + 459 * e + 128) >> 8; /* BT.709 limited range */
            const int g = (298 * cc - 55 * d - 136 * e + 128) >> 8;
            const int b = (298 * cc + 541 * d + 128) >> 8;
            out_row[x * 4 + 0] = clamp_u8(r);
            out_row[x * 4 + 1] = clamp_u8(g);
            out_row[x * 4 + 2] = clamp_u8(b);
            out_row[x * 4 + 3] = 255;
        }
    }
}

/* Read the last texture submitted by win_capture back to CPU RGBA. Used by the
   Windows screenshot path, where there is no OpenGL texture to read from.
   The returned buffer is malloc'ed and must be free'd by the caller. */
bool gsr_video_encoder_d3d11_readback_bgra(uint8_t **out_rgba, int *out_w, int *out_h) {
    if (out_rgba)
        *out_rgba = NULL;
    if (out_w)
        *out_w = 0;
    if (out_h)
        *out_h = 0;
    if (!out_rgba || !out_w || !out_h)
        return false;

    InitOnceExecuteOnce(&g_d3d11_handoff_once, init_handoff_lock_cb, NULL, NULL);
    EnterCriticalSection(&g_d3d11_handoff_lock);
    ID3D11Device *device = g_submitted_device;
    ID3D11DeviceContext *context = g_submitted_context;
    ID3D11Texture2D *texture = g_submitted_texture;
    if (device) ID3D11Device_AddRef(device);
    if (context) ID3D11DeviceContext_AddRef(context);
    if (texture) ID3D11Texture2D_AddRef(texture);
    LeaveCriticalSection(&g_d3d11_handoff_lock);

    if (!device || !context || !texture) {
        if (texture) ID3D11Texture2D_Release(texture);
        if (context) ID3D11DeviceContext_Release(context);
        if (device) ID3D11Device_Release(device);
        return false;
    }

    bool success = false;
    D3D11_TEXTURE2D_DESC desc;
    D3D11_TEXTURE2D_DESC staging_desc;
    D3D11_MAPPED_SUBRESOURCE mapped;
    ID3D11Texture2D *staging = NULL;
    ID3D11Texture2D_GetDesc(texture, &desc);
    const int w = (int)desc.Width;
    const int h = (int)desc.Height;
    const bool is_nv12 = desc.Format == DXGI_FORMAT_NV12;
    const bool is_bgra = desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM || desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    const bool is_rgba = desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM || desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;

    if (w <= 0 || h <= 0 || (!is_nv12 && !is_bgra && !is_rgba))
        goto done;

    memset(&staging_desc, 0, sizeof(staging_desc));
    staging_desc.Width = (UINT)w;
    staging_desc.Height = (UINT)h;
    staging_desc.MipLevels = 1;
    staging_desc.ArraySize = 1;
    staging_desc.Format = desc.Format;
    staging_desc.SampleDesc.Count = 1;
    staging_desc.SampleDesc.Quality = 0;
    staging_desc.Usage = D3D11_USAGE_STAGING;
    staging_desc.BindFlags = 0;
    staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    staging_desc.MiscFlags = 0;

    if (FAILED(ID3D11Device_CreateTexture2D(device, &staging_desc, NULL, &staging)))
        goto done;

    ID3D11DeviceContext_CopyResource(context, (ID3D11Resource*)staging, (ID3D11Resource*)texture);

    memset(&mapped, 0, sizeof(mapped));
    if (SUCCEEDED(ID3D11DeviceContext_Map(context, (ID3D11Resource*)staging, 0, D3D11_MAP_READ, 0, &mapped))) {
        uint8_t *rgba = (uint8_t*)malloc((size_t)w * (size_t)h * 4);
        if (rgba) {
            const int out_pitch = w * 4;
            if (is_nv12) {
                const uint8_t *y_plane = (const uint8_t*)mapped.pData;
                const uint8_t *uv_plane = y_plane + (size_t)mapped.RowPitch * desc.Height;
                nv12_to_rgba(y_plane, (int)mapped.RowPitch, uv_plane, (int)mapped.RowPitch, w, h, rgba, out_pitch);
            } else {
                for (int y = 0; y < h; ++y) {
                    const uint8_t *src_row = (const uint8_t*)mapped.pData + (size_t)y * mapped.RowPitch;
                    uint8_t *dst_row = rgba + (size_t)y * out_pitch;
                    memcpy(dst_row, src_row, (size_t)w * 4);
                    if (is_bgra) {
                        for (int x = 0; x < w; ++x) {
                            const uint8_t tmp = dst_row[x * 4 + 0];
                            dst_row[x * 4 + 0] = dst_row[x * 4 + 2];
                            dst_row[x * 4 + 2] = tmp;
                        }
                    }
                    for (int x = 0; x < w; ++x)
                        dst_row[x * 4 + 3] = 255;
                }
            }

            *out_rgba = rgba;
            *out_w = w;
            *out_h = h;
            success = true;
        }
        ID3D11DeviceContext_Unmap(context, (ID3D11Resource*)staging, 0);
    }

    if (staging)
        ID3D11Texture2D_Release(staging);

    done:
    ID3D11Texture2D_Release(texture);
    ID3D11DeviceContext_Release(context);
    ID3D11Device_Release(device);
    return success;
}

static void gsr_video_encoder_d3d11_copy_textures_to_frame(gsr_video_encoder *encoder, AVFrame *frame, gsr_color_conversion *color_conversion) {
    (void)color_conversion;
    gsr_video_encoder_d3d11 *self = (gsr_video_encoder_d3d11*)encoder->priv;

    InitOnceExecuteOnce(&g_d3d11_handoff_once, init_handoff_lock_cb, NULL, NULL);
    EnterCriticalSection(&g_d3d11_handoff_lock);
    ID3D11Device *src_dev = g_submitted_device;
    ID3D11DeviceContext *src_ctx = g_submitted_context;
    ID3D11Texture2D *src_tex = g_submitted_texture;
    if (src_dev) ID3D11Device_AddRef(src_dev);
    if (src_ctx) ID3D11DeviceContext_AddRef(src_ctx);
    if (src_tex) ID3D11Texture2D_AddRef(src_tex);
    LeaveCriticalSection(&g_d3d11_handoff_lock);

    if (!src_tex || !src_dev || !src_ctx) {
        if (src_tex) ID3D11Texture2D_Release(src_tex);
        if (src_ctx) ID3D11DeviceContext_Release(src_ctx);
        if (src_dev) ID3D11Device_Release(src_dev);
        return;
    }

    if (self->use_hw_frames && self->hw_frames_ctx) {
        av_frame_unref(frame);
        if (av_hwframe_get_buffer(self->hw_frames_ctx, frame, 0) >= 0) {
            AVHWDeviceContext *hw_dev_ctx = (AVHWDeviceContext*)self->hw_device_ctx->data;
            AVD3D11VADeviceContext *d3d11va = (AVD3D11VADeviceContext*)hw_dev_ctx->hwctx;
            ID3D11Texture2D *dst_tex = (ID3D11Texture2D*)frame->data[0];
            UINT dst_subresource = (UINT)(intptr_t)frame->data[1];

            D3D11_TEXTURE2D_DESC dst_desc;
            ID3D11Texture2D_GetDesc(dst_tex, &dst_desc);
            D3D11_TEXTURE2D_DESC src_desc_check;
            ID3D11Texture2D_GetDesc(src_tex, &src_desc_check);
            const bool same_format = src_desc_check.Format == dst_desc.Format;
            if (d3d11va->device == src_dev && same_format) {
                /* Same ID3D11Device: straight GPU->GPU copy into the encoder's
                   frame texture. No Map/Unmap and no BGRA->YUV on the CPU. */
                D3D11_TEXTURE2D_DESC src_desc;
                ID3D11Texture2D_GetDesc(src_tex, &src_desc);
                const UINT copy_w = (UINT)(frame->width < (int)src_desc.Width ? frame->width : (int)src_desc.Width);
                const UINT copy_h = (UINT)(frame->height < (int)src_desc.Height ? frame->height : (int)src_desc.Height);
                D3D11_BOX box = { 0, 0, 0, copy_w, copy_h, 1 };
                d3d11va->lock(d3d11va->lock_ctx);
                ID3D11DeviceContext_CopySubresourceRegion(d3d11va->device_context,
                                                          (ID3D11Resource*)dst_tex, dst_subresource,
                                                          0, 0, 0,
                                                          (ID3D11Resource*)src_tex, 0, &box);
                /* Submit the command list to WDDM before handing dst_tex to the
                   encoder thread so NVENC cannot read stale pooled contents. */
                ID3D11DeviceContext_Flush(d3d11va->device_context);
                d3d11va->unlock(d3d11va->lock_ctx);
                atomic_fetch_add_explicit(&g_zero_copy_copies, 1, memory_order_relaxed);
            } else {
                /* Cross-device fallback via shared handle or CPU staging */
                IDXGIResource *dxgi_res = NULL;
                HANDLE shared_handle = NULL;
                bool copied = false;
                if (SUCCEEDED(ID3D11Texture2D_QueryInterface(src_tex, &IID_IDXGIResource, (void**)&dxgi_res))) {
                    if (SUCCEEDED(IDXGIResource_GetSharedHandle(dxgi_res, &shared_handle)) && shared_handle) {
                        ID3D11Texture2D *opened_tex = NULL;
                        if (SUCCEEDED(ID3D11Device_OpenSharedResource(d3d11va->device, shared_handle, &IID_ID3D11Texture2D, (void**)&opened_tex))) {
                            d3d11va->lock(d3d11va->lock_ctx);
                            ID3D11DeviceContext_CopySubresourceRegion(d3d11va->device_context,
                                                                      (ID3D11Resource*)dst_tex, dst_subresource,
                                                                      0, 0, 0,
                                                                      (ID3D11Resource*)opened_tex, 0, NULL);
                            ID3D11DeviceContext_Flush(d3d11va->device_context);
                            d3d11va->unlock(d3d11va->lock_ctx);
                            ID3D11Texture2D_Release(opened_tex);
                            copied = true;
                        }
                    }
                    IDXGIResource_Release(dxgi_res);
                }
                if (!copied) {
                    atomic_fetch_add_explicit(&g_staging_copies, 1, memory_order_relaxed);
                    /* Staging upload to hw_frame texture via D3D11_USAGE_STAGING NV12 + CopySubresourceRegion */
                    D3D11_TEXTURE2D_DESC desc;
                    ID3D11Texture2D_GetDesc(src_tex, &desc);
                    const bool is_nv12_src = (desc.Format == DXGI_FORMAT_NV12);
                    const bool is_bgra_src = (desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM);
                    const bool is_rgba_src = (desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM);

                    if ((is_nv12_src || is_bgra_src || is_rgba_src) &&
                        ensure_staging_tex(src_dev, &self->staging_tex, &self->staging_w, &self->staging_h, &self->staging_fmt,
                                           (int)desc.Width, (int)desc.Height, desc.Format, D3D11_CPU_ACCESS_READ) &&
                        ensure_staging_tex(d3d11va->device, &self->upload_tex, &self->upload_w, &self->upload_h, NULL,
                                           frame->width, frame->height, DXGI_FORMAT_NV12, D3D11_CPU_ACCESS_WRITE)) {
                        ID3D11DeviceContext_CopyResource(src_ctx, (ID3D11Resource*)self->staging_tex, (ID3D11Resource*)src_tex);
                        D3D11_MAPPED_SUBRESOURCE src_mapped;
                        if (SUCCEEDED(ID3D11DeviceContext_Map(src_ctx, (ID3D11Resource*)self->staging_tex, 0, D3D11_MAP_READ, 0, &src_mapped))) {
                            d3d11va->lock(d3d11va->lock_ctx);
                            D3D11_MAPPED_SUBRESOURCE dst_mapped;
                            if (SUCCEEDED(ID3D11DeviceContext_Map(d3d11va->device_context, (ID3D11Resource*)self->upload_tex, 0, D3D11_MAP_WRITE, 0, &dst_mapped))) {
                                const int w = frame->width < (int)desc.Width ? frame->width : (int)desc.Width;
                                const int h = frame->height < (int)desc.Height ? frame->height : (int)desc.Height;
                                uint8_t *dst_y = (uint8_t*)dst_mapped.pData;
                                uint8_t *dst_uv = dst_y + (size_t)dst_mapped.RowPitch * frame->height;

                                if (is_nv12_src) {
                                    const uint8_t *src_y = (const uint8_t*)src_mapped.pData;
                                    const uint8_t *src_uv = src_y + (size_t)src_mapped.RowPitch * desc.Height;
                                    for (int y = 0; y < h; ++y)
                                        memcpy(dst_y + (size_t)y * dst_mapped.RowPitch, src_y + (size_t)y * src_mapped.RowPitch, (size_t)w);
                                    for (int y = 0; y < h / 2; ++y)
                                        memcpy(dst_uv + (size_t)y * dst_mapped.RowPitch, src_uv + (size_t)y * src_mapped.RowPitch, (size_t)w);
                                } else {
                                    convert_bgra8_to_yuv((const uint8_t*)src_mapped.pData, (int)src_mapped.RowPitch,
                                                         dst_y, (int)dst_mapped.RowPitch,
                                                         dst_uv, (int)dst_mapped.RowPitch,
                                                         NULL, 0, w, h, true, is_rgba_src, self->full_range);
                                }

                                ID3D11DeviceContext_Unmap(d3d11va->device_context, (ID3D11Resource*)self->upload_tex, 0);
                                ID3D11DeviceContext_CopySubresourceRegion(d3d11va->device_context,
                                                                          (ID3D11Resource*)dst_tex, dst_subresource,
                                                                          0, 0, 0,
                                                                          (ID3D11Resource*)self->upload_tex, 0, NULL);
                            }
                            d3d11va->unlock(d3d11va->lock_ctx);
                            ID3D11DeviceContext_Unmap(src_ctx, (ID3D11Resource*)self->staging_tex, 0);
                        }
                    }
                }
            }
        }
    } else if (av_frame_make_writable(frame) >= 0) {
        copy_texture_to_sw_nv12(self, src_dev, src_ctx, src_tex, frame);
    }

    ID3D11Texture2D_Release(src_tex);
    ID3D11DeviceContext_Release(src_ctx);
    ID3D11Device_Release(src_dev);
}

static void gsr_video_encoder_d3d11_get_textures(gsr_video_encoder *encoder, unsigned int *textures, vec2i *texture_sizes, int *num_textures, gsr_destination_color *destination_color) {
    (void)encoder;
    (void)textures;
    (void)texture_sizes;
    if (num_textures)
        *num_textures = 0;
    if (destination_color)
        *destination_color = GSR_DESTINATION_COLOR_NV12;
}

bool gsr_video_encoder_d3d11_get_hw_device(gsr_video_encoder *encoder, void **device, void **context) {
    if (device) *device = NULL;
    if (context) *context = NULL;
    if (!encoder || !encoder->priv)
        return false;
    gsr_video_encoder_d3d11 *self = (gsr_video_encoder_d3d11*)encoder->priv;
    if (!self->use_hw_frames || !self->hw_device_ctx)
        return false;
    AVHWDeviceContext *hw_dev_ctx = (AVHWDeviceContext*)self->hw_device_ctx->data;
    AVD3D11VADeviceContext *d3d11va = (AVD3D11VADeviceContext*)hw_dev_ctx->hwctx;
    if (device) *device = d3d11va->device;
    if (context) *context = d3d11va->device_context;
    return true;
}

void gsr_video_encoder_d3d11_get_copy_stats(uint64_t *zero_copy_copies, uint64_t *staging_copies) {
    if (zero_copy_copies)
        *zero_copy_copies = atomic_load_explicit(&g_zero_copy_copies, memory_order_relaxed);
    if (staging_copies)
        *staging_copies = atomic_load_explicit(&g_staging_copies, memory_order_relaxed);
}

static void gsr_video_encoder_d3d11_destroy(gsr_video_encoder *encoder, AVCodecContext *video_codec_context) {
    (void)video_codec_context;
    if (!encoder)
        return;
    gsr_video_encoder_d3d11 *self = (gsr_video_encoder_d3d11*)encoder->priv;
    if (self) {
        if (self->upload_tex)
            ID3D11Texture2D_Release(self->upload_tex);
        if (self->staging_tex)
            ID3D11Texture2D_Release(self->staging_tex);
        av_buffer_unref(&self->hw_frames_ctx);
        av_buffer_unref(&self->hw_device_ctx);
        if (self->hw_lock_initialized) {
            self->hw_lock_initialized = false;
            DeleteCriticalSection(&self->hw_lock);
        }
        free(self);
    }
    free(encoder);
}

gsr_video_encoder* gsr_video_encoder_d3d11_create(const gsr_video_encoder_d3d11_params *params) {
    if (!params)
        return NULL;

    gsr_video_encoder *encoder = (gsr_video_encoder*)calloc(1, sizeof(gsr_video_encoder));
    gsr_video_encoder_d3d11 *priv = (gsr_video_encoder_d3d11*)calloc(1, sizeof(gsr_video_encoder_d3d11));
    if (!encoder || !priv) {
        free(encoder);
        free(priv);
        return NULL;
    }

    priv->params = *params;
    encoder->priv = priv;
    encoder->start = gsr_video_encoder_d3d11_start;
    encoder->destroy = gsr_video_encoder_d3d11_destroy;
    encoder->copy_textures_to_frame = gsr_video_encoder_d3d11_copy_textures_to_frame;
    encoder->get_textures = gsr_video_encoder_d3d11_get_textures;
    return encoder;
}

#else /* !_WIN32 */

void gsr_video_encoder_d3d11_submit_texture(void *d3d_device, void *d3d_context, void *d3d_texture) {
    (void)d3d_device;
    (void)d3d_context;
    (void)d3d_texture;
}

void gsr_video_encoder_d3d11_set_capture_device(void *d3d_device, void *d3d_context) {
    (void)d3d_device;
    (void)d3d_context;
}

bool gsr_video_encoder_d3d11_get_hw_device(gsr_video_encoder *encoder, void **device, void **context) {
    (void)encoder;
    if (device) *device = NULL;
    if (context) *context = NULL;
    return false;
}

void gsr_video_encoder_d3d11_get_copy_stats(uint64_t *zero_copy_copies, uint64_t *staging_copies) {
    if (zero_copy_copies) *zero_copy_copies = 0;
    if (staging_copies) *staging_copies = 0;
}

void gsr_d3d11_bgra_to_nv12(const uint8_t *bgra, int src_pitch,
                            uint8_t *dst_y, int dst_y_pitch,
                            uint8_t *dst_uv, int dst_uv_pitch,
                            int w, int h, bool full_range) {
    (void)bgra; (void)src_pitch; (void)dst_y; (void)dst_y_pitch;
    (void)dst_uv; (void)dst_uv_pitch; (void)w; (void)h; (void)full_range;
}

bool gsr_video_encoder_d3d11_readback_bgra(uint8_t **out_rgba, int *out_w, int *out_h) {
    if (out_rgba) *out_rgba = NULL;
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
    return false;
}

gsr_video_encoder* gsr_video_encoder_d3d11_create(const gsr_video_encoder_d3d11_params *params) {
    (void)params;
    return NULL;
}

#endif /* _WIN32 */
