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
#include <dxgi.h>
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
#include <libavutil/pixfmt.h>

#include <stdlib.h>
#include <string.h>

typedef struct {
    gsr_video_encoder_d3d11_params params;
    AVBufferRef *hw_device_ctx;
    AVBufferRef *hw_frames_ctx;
    bool use_hw_frames;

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

static BOOL CALLBACK init_handoff_lock_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    InitializeCriticalSection(&g_d3d11_handoff_lock);
    return TRUE;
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
    return strcmp(ffmpeg_name, "libx264") == 0 || strcmp(ffmpeg_name, "libx265") == 0;
}

static bool gsr_video_encoder_d3d11_start(gsr_video_encoder *encoder, AVCodecContext *video_codec_context, AVFrame *frame) {
    gsr_video_encoder_d3d11 *self = (gsr_video_encoder_d3d11*)encoder->priv;

    video_codec_context->width = FFALIGN(video_codec_context->width, 2);
    video_codec_context->height = FFALIGN(video_codec_context->height, 2);
    frame->width = video_codec_context->width;
    frame->height = video_codec_context->height;

    const char *ffmpeg_enc = souris_win_ffmpeg_encoder_name(self->params.encoder_backend,
                                                            self->params.codec_name ? self->params.codec_name : "h264");
    const bool is_sw = encoder_is_software_fallback(ffmpeg_enc);
    self->use_hw_frames = false;

    if (!is_sw) {
        int err = av_hwdevice_ctx_create(&self->hw_device_ctx, AV_HWDEVICE_TYPE_D3D11VA, NULL, NULL, 0);
        if (err >= 0 && self->hw_device_ctx) {
            self->hw_frames_ctx = av_hwframe_ctx_alloc(self->hw_device_ctx);
            if (self->hw_frames_ctx) {
                AVHWFramesContext *frames_ctx = (AVHWFramesContext*)self->hw_frames_ctx->data;
                frames_ctx->format = AV_PIX_FMT_D3D11;
                frames_ctx->sw_format = (self->params.color_depth == GSR_COLOR_DEPTH_10_BITS) ? AV_PIX_FMT_P010 : AV_PIX_FMT_NV12;
                frames_ctx->width = video_codec_context->width;
                frames_ctx->height = video_codec_context->height;
                frames_ctx->initial_pool_size = 4;

                if (av_hwframe_ctx_init(self->hw_frames_ctx) >= 0) {
                    video_codec_context->pix_fmt = AV_PIX_FMT_D3D11;
                    video_codec_context->hw_frames_ctx = av_buffer_ref(self->hw_frames_ctx);
                    frame->format = AV_PIX_FMT_D3D11;
                    self->use_hw_frames = true;
                    gsr_log(GSR_LOG_LEVEL_INFO, "d3d11_encoder: initialized AV_PIX_FMT_D3D11 (%s, %dx%d)",
                            ffmpeg_enc, video_codec_context->width, video_codec_context->height);
                    return true;
                }
                av_buffer_unref(&self->hw_frames_ctx);
            }
            av_buffer_unref(&self->hw_device_ctx);
        }
        gsr_log(GSR_LOG_LEVEL_WARNING, "d3d11_encoder: AV_HWDEVICE_TYPE_D3D11VA unavailable for %s, falling back to NV12 CPU frame", ffmpeg_enc);
    }

    /* Software or CPU-backed fallback (NV12 / YUV420P) */
    if (video_codec_context->pix_fmt == AV_PIX_FMT_NONE || video_codec_context->pix_fmt == AV_PIX_FMT_D3D11)
        video_codec_context->pix_fmt = AV_PIX_FMT_NV12;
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
                                 int w, int h, bool is_nv12, bool swap_rb) {
    const int r_idx = swap_rb ? 0 : 2;
    const int g_idx = 1;
    const int b_idx = swap_rb ? 2 : 0;

    for (int y = 0; y < h; ++y) {
        const uint8_t *srow = src + (size_t)y * src_pitch;
        uint8_t *yrow = dst_y + (size_t)y * dst_y_pitch;
        for (int x = 0; x < w; ++x) {
            const uint8_t *px = srow + (size_t)x * 4;
            const int r = px[r_idx];
            const int g = px[g_idx];
            const int b = px[b_idx];
            yrow[x] = clamp_u8(((66 * r + 129 * g + 25 * b + 128) >> 8) + 16);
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
            const uint8_t u = clamp_u8(((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128);
            const uint8_t v = clamp_u8(((112 * r - 94 * g - 18 * b + 128) >> 8) + 128);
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
        }
    } else {
        const bool is_nv12_dst = (frame->format == AV_PIX_FMT_NV12);
        convert_bgra8_to_yuv((const uint8_t*)mapped.pData, (int)mapped.RowPitch,
                             frame->data[0], frame->linesize[0],
                             frame->data[1], frame->linesize[1],
                             is_nv12_dst ? NULL : frame->data[2], is_nv12_dst ? 0 : frame->linesize[2],
                             w, h, is_nv12_dst, is_rgba_src);
    }

    ID3D11DeviceContext_Unmap(src_ctx, (ID3D11Resource*)self->staging_tex, 0);
    return true;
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

            if (d3d11va->device == src_dev) {
                d3d11va->lock(d3d11va->lock_ctx);
                ID3D11DeviceContext_CopySubresourceRegion(d3d11va->device_context,
                                                          (ID3D11Resource*)dst_tex, dst_subresource,
                                                          0, 0, 0,
                                                          (ID3D11Resource*)src_tex, 0, NULL);
                d3d11va->unlock(d3d11va->lock_ctx);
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
                            d3d11va->unlock(d3d11va->lock_ctx);
                            ID3D11Texture2D_Release(opened_tex);
                            copied = true;
                        }
                    }
                    IDXGIResource_Release(dxgi_res);
                }
                if (!copied) {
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
                                                         NULL, 0, w, h, true, is_rgba_src);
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

gsr_video_encoder* gsr_video_encoder_d3d11_create(const gsr_video_encoder_d3d11_params *params) {
    (void)params;
    return NULL;
}

#endif /* _WIN32 */
