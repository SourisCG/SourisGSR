/* SourisGSR — Windows 11 D3D11 GPU Scaler & Format Converter
   Copyright (C) 2026 SourisGSR Contributors
   License: GPL-3.0-only
*/

#ifdef _WIN32

#include "d3d11_scaler.h"
#include "../../../include/log.h"

#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <new>
#include <string.h>
#include <math.h>

typedef HRESULT (WINAPI *pfn_D3DCompile)(
    LPCVOID pSrcData,
    SIZE_T SrcDataSize,
    LPCSTR pSourceName,
    const D3D_SHADER_MACRO *pDefines,
    ID3DInclude *pInclude,
    LPCSTR pEntrypoint,
    LPCSTR pTarget,
    UINT Flags1,
    UINT Flags2,
    ID3DBlob **ppCode,
    ID3DBlob **ppErrorMsgs
);

struct alignas(16) ScalerCB {
    float src_size[2];
    float dst_size[2];
    int scaler_mode; /* 1=Lanczos3, 2=Bicubic, 3=Area, 4=Bilinear */
    float cas_sharpness;
    int pass_axis; /* 0=Horizontal, 1=Vertical */
    float _pad;
};

static const char *SOURIS_D3D11_HLSL_SHADER =
"cbuffer ScalerParams : register(b0) {\n"
"    float2 src_size;\n"
"    float2 dst_size;\n"
"    int scaler_mode;\n"
"    float cas_sharpness;\n"
"    int pass_axis;\n"
"    float _pad;\n"
"};\n"
"Texture2D<float4> SrcTex : register(t0);\n"
"SamplerState LinearSampler : register(s0);\n"
"SamplerState PointSampler : register(s1);\n"
"\n"
"struct VSOut {\n"
"    float4 pos : SV_Position;\n"
"    float2 uv  : TEXCOORD0;\n"
"};\n"
"\n"
"VSOut VS_Main(uint vid : SV_VertexID) {\n"
"    VSOut o;\n"
"    float2 uv = float2((vid << 1) & 2, vid & 2);\n"
"    o.pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);\n"
"    o.uv = uv;\n"
"    return o;\n"
"}\n"
"\n"
"float sinc_norm(float x) {\n"
"    x = abs(x);\n"
"    if (x < 1e-4) return 1.0;\n"
"    float pix = 3.14159265 * x;\n"
"    return sin(pix) / pix;\n"
"}\n"
"\n"
"float lanczos3(float x) {\n"
"    x = abs(x);\n"
"    if (x >= 3.0) return 0.0;\n"
"    return sinc_norm(x) * sinc_norm(x / 3.0);\n"
"}\n"
"\n"
"float catmull_rom(float x) {\n"
"    x = abs(x);\n"
"    if (x >= 2.0) return 0.0;\n"
"    if (x < 1.0) return 0.5 * (2.0 + x * x * (-5.0 + 3.0 * x));\n"
"    return 0.5 * (4.0 + x * (-8.0 + x * (5.0 - x)));\n"
"}\n"
"\n"
"float4 SampleLanczos3(float2 uv) {\n"
"    float2 texel = 1.0 / src_size;\n"
"    float2 scale = max(src_size / dst_size, float2(1.0, 1.0));\n"
"    float2 src_pos = uv * src_size - 0.5;\n"
"    float2 base = floor(src_pos);\n"
"    float2 frac_pos = src_pos - base;\n"
"    float4 sum = float4(0, 0, 0, 0);\n"
"    float wsum = 0.0;\n"
"    [unroll] for (int y = -2; y <= 3; ++y) {\n"
"        float wy = lanczos3(((float)y - frac_pos.y) / scale.y);\n"
"        [unroll] for (int x = -2; x <= 3; ++x) {\n"
"            float wx = lanczos3(((float)x - frac_pos.x) / scale.x);\n"
"            float w = wx * wy;\n"
"            float2 sample_uv = (base + float2(x, y) + 0.5) * texel;\n"
"            sum += SrcTex.SampleLevel(PointSampler, sample_uv, 0) * w;\n"
"            wsum += w;\n"
"        }\n"
"    }\n"
"    return saturate(sum / max(wsum, 1e-5));\n"
"}\n"
"\n"
"float4 SampleBicubic(float2 uv) {\n"
"    float2 texel = 1.0 / src_size;\n"
"    float2 scale = max(src_size / dst_size, float2(1.0, 1.0));\n"
"    float2 src_pos = uv * src_size - 0.5;\n"
"    float2 base = floor(src_pos);\n"
"    float2 frac_pos = src_pos - base;\n"
"    float4 sum = float4(0, 0, 0, 0);\n"
"    float wsum = 0.0;\n"
"    [unroll] for (int y = -1; y <= 2; ++y) {\n"
"        float wy = catmull_rom(((float)y - frac_pos.y) / scale.y);\n"
"        [unroll] for (int x = -1; x <= 2; ++x) {\n"
"            float wx = catmull_rom(((float)x - frac_pos.x) / scale.x);\n"
"            float w = wx * wy;\n"
"            float2 sample_uv = (base + float2(x, y) + 0.5) * texel;\n"
"            sum += SrcTex.SampleLevel(PointSampler, sample_uv, 0) * w;\n"
"            wsum += w;\n"
"        }\n"
"    }\n"
"    return saturate(sum / max(wsum, 1e-5));\n"
"}\n"
"\n"
"float4 SampleArea(float2 uv) {\n"
"    float2 texel = 1.0 / src_size;\n"
"    float2 scale = max(src_size / dst_size, float2(1.0, 1.0));\n"
"    float2 half_box = 0.5 * scale * texel;\n"
"    float4 sum = float4(0, 0, 0, 0);\n"
"    const int N = 4;\n"
"    [unroll] for (int y = 0; y < N; ++y) {\n"
"        float oy = ((float)y + 0.5) / (float)N * 2.0 - 1.0;\n"
"        [unroll] for (int x = 0; x < N; ++x) {\n"
"            float ox = ((float)x + 0.5) / (float)N * 2.0 - 1.0;\n"
"            sum += SrcTex.SampleLevel(LinearSampler, uv + float2(ox, oy) * half_box, 0);\n"
"        }\n"
"    }\n"
"    return sum / (float)(N * N);\n"
"}\n"
"\n"
"float4 PS_Scale(VSOut input) : SV_Target {\n"
"    if (scaler_mode == 1) return SampleLanczos3(input.uv);\n"
"    if (scaler_mode == 2) return SampleBicubic(input.uv);\n"
"    if (scaler_mode == 3) return SampleArea(input.uv);\n"
"    return SrcTex.SampleLevel(LinearSampler, input.uv, 0);\n"
"}\n"
"\n"
"float4 PS_ScaleSep(VSOut input) : SV_Target {\n"
"    bool horiz = (pass_axis == 0);\n"
"    float src_dim = horiz ? src_size.x : src_size.y;\n"
"    float dst_dim = horiz ? dst_size.x : dst_size.y;\n"
"    float coord = horiz ? input.uv.x : input.uv.y;\n"
"    float texel = 1.0 / src_dim;\n"
"    float scale = max(src_dim / dst_dim, 1.0);\n"
"    float src_pos = coord * src_dim - 0.5;\n"
"    float base = floor(src_pos);\n"
"    float frac_pos = src_pos - base;\n"
"    float4 sum = float4(0, 0, 0, 0);\n"
"    float wsum = 0.0;\n"
"    if (scaler_mode == 1) {\n"
"        [unroll] for (int i = -2; i <= 3; ++i) {\n"
"            float w = lanczos3(((float)i - frac_pos) / scale);\n"
"            float u_coord = (base + (float)i + 0.5) * texel;\n"
"            float2 sample_uv = horiz ? float2(u_coord, input.uv.y) : float2(input.uv.x, u_coord);\n"
"            sum += SrcTex.SampleLevel(PointSampler, sample_uv, 0) * w;\n"
"            wsum += w;\n"
"        }\n"
"        return saturate(sum / max(wsum, 1e-5));\n"
"    }\n"
"    [unroll] for (int i = -1; i <= 2; ++i) {\n"
"        float w = catmull_rom(((float)i - frac_pos) / scale);\n"
"        float u_coord = (base + (float)i + 0.5) * texel;\n"
"        float2 sample_uv = horiz ? float2(u_coord, input.uv.y) : float2(input.uv.x, u_coord);\n"
"        sum += SrcTex.SampleLevel(PointSampler, sample_uv, 0) * w;\n"
"        wsum += w;\n"
"    }\n"
"    return saturate(sum / max(wsum, 1e-5));\n"
"}\n"
"\n"
"float4 PS_CAS(VSOut input) : SV_Target {\n"
"    float3 center = SrcTex.SampleLevel(PointSampler, input.uv, 0).rgb;\n"
"    if (cas_sharpness <= 0.001) return float4(center, 1.0);\n"
"    float2 step_uv = 1.0 / dst_size;\n"
"    float3 b = SrcTex.SampleLevel(PointSampler, input.uv + float2(0, -step_uv.y), 0).rgb;\n"
"    float3 d = SrcTex.SampleLevel(PointSampler, input.uv + float2(-step_uv.x, 0), 0).rgb;\n"
"    float3 f = SrcTex.SampleLevel(PointSampler, input.uv + float2(step_uv.x, 0), 0).rgb;\n"
"    float3 h = SrcTex.SampleLevel(PointSampler, input.uv + float2(0, step_uv.y), 0).rgb;\n"
"    float3 mn = min(center, min(min(b, d), min(f, h)));\n"
"    float3 mx = max(center, max(max(b, d), max(f, h)));\n"
"    float3 amp = sqrt(saturate(min(mn, 1.0 - mx) / max(mx, 1e-4)));\n"
"    float3 w = amp * (-0.20 * saturate(cas_sharpness));\n"
"    float3 res = saturate((w * (b + d + f + h) + center) / (4.0 * w + 1.0));\n"
"    return float4(res, 1.0);\n"
"}\n";

static constexpr int SOURIS_VIEW_CACHE_SIZE = 8;

struct SrvCacheEntry {
    ID3D11Texture2D *tex = nullptr;
    ID3D11ShaderResourceView *srv = nullptr;
    UINT width = 0;
    UINT height = 0;
    DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
};

struct VpInputCacheEntry {
    ID3D11Texture2D *tex = nullptr;
    ID3D11VideoProcessorInputView *view = nullptr;
};

struct souris_d3d11_scaler {
    ID3D11Device *device = nullptr;
    ID3D11DeviceContext *context = nullptr;

    /* HLSL pipeline */
    bool hlsl_ready = false;
    ID3D11VertexShader *vs = nullptr;
    ID3D11PixelShader *ps_scale = nullptr;
    ID3D11PixelShader *ps_scale_sep = nullptr;
    ID3D11PixelShader *ps_cas = nullptr;
    ID3D11Buffer *cb = nullptr;
    ID3D11SamplerState *linear_sampler = nullptr;
    ID3D11SamplerState *point_sampler = nullptr;

    /* Cached SRVs for rotating WGC pool textures */
    SrvCacheEntry srv_cache[SOURIS_VIEW_CACHE_SIZE];
    int srv_cache_next = 0;

    /* Source copy if input texture lacks D3D11_BIND_SHADER_RESOURCE */
    ID3D11Texture2D *src_copy_tex = nullptr;
    ID3D11ShaderResourceView *src_copy_srv = nullptr;
    int src_copy_w = 0;
    int src_copy_h = 0;
    DXGI_FORMAT src_copy_fmt = DXGI_FORMAT_UNKNOWN;

    /* Intermediate horizontal pass target for separable scaling */
    ID3D11Texture2D *horiz_tex = nullptr;
    ID3D11RenderTargetView *horiz_rtv = nullptr;
    ID3D11ShaderResourceView *horiz_srv = nullptr;
    int horiz_w = 0;
    int horiz_h = 0;

    /* Scaled BGRA intermediate / output */
    ID3D11Texture2D *bgra_tex = nullptr;
    ID3D11RenderTargetView *bgra_rtv = nullptr;
    ID3D11ShaderResourceView *bgra_srv = nullptr;
    int dst_w = 0;
    int dst_h = 0;

    /* CAS output when cas_sharpness > 0 */
    ID3D11Texture2D *cas_tex = nullptr;
    ID3D11RenderTargetView *cas_rtv = nullptr;

    /* NV12 output & VideoProcessor */
    ID3D11VideoDevice *video_dev = nullptr;
    ID3D11VideoContext *video_ctx = nullptr;
    ID3D11VideoProcessorEnumerator *vp_enum = nullptr;
    ID3D11VideoProcessor *vp = nullptr;
    VpInputCacheEntry vp_input_cache[SOURIS_VIEW_CACHE_SIZE];
    int vp_input_cache_next = 0;
    bool full_range = false;
    bool vp_state_dirty = true;
    int vp_src_w = 0;
    int vp_src_h = 0;
    int vp_dst_w = 0;
    int vp_dst_h = 0;

    ID3D11Texture2D *nv12_tex = nullptr;
    ID3D11VideoProcessorOutputView *nv12_pov = nullptr;
    int nv12_w = 0;
    int nv12_h = 0;

    ID3D11Texture2D *p010_tex = nullptr;
    ID3D11VideoProcessorOutputView *p010_pov = nullptr;
    int p010_w = 0;
    int p010_h = 0;

    /* Tiny BGRA target used to hash static content for damage detection. */
    ID3D11Texture2D *hash_tex = nullptr;
    ID3D11RenderTargetView *hash_rtv = nullptr;
    ID3D11Texture2D *hash_staging = nullptr;
};

template <typename T>
static void safe_release(T *&ptr) {
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

static void clear_srv_cache(souris_d3d11_scaler *s) {
    for (int i = 0; i < SOURIS_VIEW_CACHE_SIZE; ++i) {
        safe_release(s->srv_cache[i].srv);
        safe_release(s->srv_cache[i].tex);
        s->srv_cache[i].width = 0;
        s->srv_cache[i].height = 0;
        s->srv_cache[i].fmt = DXGI_FORMAT_UNKNOWN;
    }
    s->srv_cache_next = 0;
}

static void clear_vp_input_cache(souris_d3d11_scaler *s) {
    for (int i = 0; i < SOURIS_VIEW_CACHE_SIZE; ++i) {
        safe_release(s->vp_input_cache[i].view);
        safe_release(s->vp_input_cache[i].tex);
    }
    s->vp_input_cache_next = 0;
}

static bool init_hlsl_pipeline(souris_d3d11_scaler *s) {
    HMODULE d3dcompiler = LoadLibraryExA("d3dcompiler_47.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!d3dcompiler) {
        gsr_log(GSR_LOG_LEVEL_WARNING, "d3d11_scaler: d3dcompiler_47.dll not found, falling back to ID3D11VideoProcessor");
        return false;
    }

    pfn_D3DCompile compile_fn = (pfn_D3DCompile)GetProcAddress(d3dcompiler, "D3DCompile");
    if (!compile_fn) {
        FreeLibrary(d3dcompiler);
        return false;
    }

    const size_t src_len = strlen(SOURIS_D3D11_HLSL_SHADER);
    ID3DBlob *vs_blob = nullptr;
    ID3DBlob *ps_scale_blob = nullptr;
    ID3DBlob *ps_scale_sep_blob = nullptr;
    ID3DBlob *ps_cas_blob = nullptr;
    ID3DBlob *err_blob = nullptr;

    HRESULT hr = compile_fn(SOURIS_D3D11_HLSL_SHADER, src_len, "souris_scaler.hlsl",
                            nullptr, nullptr, "VS_Main", "vs_5_0", 0, 0, &vs_blob, &err_blob);
    if (FAILED(hr)) {
        if (err_blob) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "d3d11_scaler: VS compile error: %s", (const char*)err_blob->GetBufferPointer());
            err_blob->Release();
        }
        FreeLibrary(d3dcompiler);
        return false;
    }
    safe_release(err_blob);

    hr = compile_fn(SOURIS_D3D11_HLSL_SHADER, src_len, "souris_scaler.hlsl",
                    nullptr, nullptr, "PS_Scale", "ps_5_0", 0, 0, &ps_scale_blob, &err_blob);
    if (FAILED(hr)) {
        if (err_blob) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "d3d11_scaler: PS_Scale compile error: %s", (const char*)err_blob->GetBufferPointer());
            err_blob->Release();
        }
        vs_blob->Release();
        FreeLibrary(d3dcompiler);
        return false;
    }
    safe_release(err_blob);

    hr = compile_fn(SOURIS_D3D11_HLSL_SHADER, src_len, "souris_scaler.hlsl",
                    nullptr, nullptr, "PS_ScaleSep", "ps_5_0", 0, 0, &ps_scale_sep_blob, &err_blob);
    if (FAILED(hr)) {
        if (err_blob) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "d3d11_scaler: PS_ScaleSep compile error: %s", (const char*)err_blob->GetBufferPointer());
            err_blob->Release();
        }
        vs_blob->Release();
        ps_scale_blob->Release();
        FreeLibrary(d3dcompiler);
        return false;
    }
    safe_release(err_blob);

    hr = compile_fn(SOURIS_D3D11_HLSL_SHADER, src_len, "souris_scaler.hlsl",
                    nullptr, nullptr, "PS_CAS", "ps_5_0", 0, 0, &ps_cas_blob, &err_blob);
    if (FAILED(hr)) {
        if (err_blob) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "d3d11_scaler: PS_CAS compile error: %s", (const char*)err_blob->GetBufferPointer());
            err_blob->Release();
        }
        vs_blob->Release();
        ps_scale_blob->Release();
        ps_scale_sep_blob->Release();
        FreeLibrary(d3dcompiler);
        return false;
    }
    safe_release(err_blob);

    hr = s->device->CreateVertexShader(vs_blob->GetBufferPointer(), vs_blob->GetBufferSize(), nullptr, &s->vs);
    if (SUCCEEDED(hr))
        hr = s->device->CreatePixelShader(ps_scale_blob->GetBufferPointer(), ps_scale_blob->GetBufferSize(), nullptr, &s->ps_scale);
    if (SUCCEEDED(hr))
        hr = s->device->CreatePixelShader(ps_scale_sep_blob->GetBufferPointer(), ps_scale_sep_blob->GetBufferSize(), nullptr, &s->ps_scale_sep);
    if (SUCCEEDED(hr))
        hr = s->device->CreatePixelShader(ps_cas_blob->GetBufferPointer(), ps_cas_blob->GetBufferSize(), nullptr, &s->ps_cas);

    vs_blob->Release();
    ps_scale_blob->Release();
    ps_scale_sep_blob->Release();
    ps_cas_blob->Release();
    FreeLibrary(d3dcompiler);

    if (FAILED(hr))
        return false;

    D3D11_BUFFER_DESC cb_desc = {};
    cb_desc.ByteWidth = sizeof(ScalerCB);
    cb_desc.Usage = D3D11_USAGE_DYNAMIC;
    cb_desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb_desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(s->device->CreateBuffer(&cb_desc, nullptr, &s->cb)))
        return false;

    D3D11_SAMPLER_DESC samp_desc = {};
    samp_desc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samp_desc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp_desc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp_desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp_desc.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(s->device->CreateSamplerState(&samp_desc, &s->linear_sampler)))
        return false;

    samp_desc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    if (FAILED(s->device->CreateSamplerState(&samp_desc, &s->point_sampler)))
        return false;

    return true;
}

static bool ensure_horiz_target(souris_d3d11_scaler *s, int w, int h) {
    if (s->horiz_tex && s->horiz_w == w && s->horiz_h == h)
        return true;

    safe_release(s->horiz_rtv);
    safe_release(s->horiz_srv);
    safe_release(s->horiz_tex);

    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = (UINT)w;
    desc.Height = (UINT)h;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags = 0;

    if (FAILED(s->device->CreateTexture2D(&desc, nullptr, &s->horiz_tex)))
        return false;
    if (FAILED(s->device->CreateRenderTargetView(s->horiz_tex, nullptr, &s->horiz_rtv)))
        return false;
    if (FAILED(s->device->CreateShaderResourceView(s->horiz_tex, nullptr, &s->horiz_srv)))
        return false;

    s->horiz_w = w;
    s->horiz_h = h;
    return true;
}

static bool ensure_bgra_targets(souris_d3d11_scaler *s, int dst_w, int dst_h) {
    if (s->bgra_tex && s->dst_w == dst_w && s->dst_h == dst_h)
        return true;

    safe_release(s->bgra_rtv);
    safe_release(s->bgra_srv);
    safe_release(s->bgra_tex);
    safe_release(s->cas_rtv);
    safe_release(s->cas_tex);

    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = (UINT)dst_w;
    desc.Height = (UINT)dst_h;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags = 0; /* private textures: no shared-handle overhead */

    if (FAILED(s->device->CreateTexture2D(&desc, nullptr, &s->bgra_tex)))
        return false;
    if (FAILED(s->device->CreateRenderTargetView(s->bgra_tex, nullptr, &s->bgra_rtv)))
        return false;
    if (FAILED(s->device->CreateShaderResourceView(s->bgra_tex, nullptr, &s->bgra_srv)))
        return false;

    desc.MiscFlags = 0;
    if (FAILED(s->device->CreateTexture2D(&desc, nullptr, &s->cas_tex)))
        return false;
    if (FAILED(s->device->CreateRenderTargetView(s->cas_tex, nullptr, &s->cas_rtv)))
        return false;

    s->dst_w = dst_w;
    s->dst_h = dst_h;
    return true;
}

static bool ensure_video_processor(souris_d3d11_scaler *s, int src_w, int src_h, int dst_w, int dst_h) {
    if (!s->video_dev || !s->video_ctx)
        return false;

    if (s->vp && s->vp_src_w == src_w && s->vp_src_h == src_h && s->vp_dst_w == dst_w && s->vp_dst_h == dst_h)
        return true;

    clear_vp_input_cache(s);
    safe_release(s->vp);
    safe_release(s->vp_enum);

    D3D11_VIDEO_PROCESSOR_CONTENT_DESC content = {};
    content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    content.InputWidth = (UINT)src_w;
    content.InputHeight = (UINT)src_h;
    content.OutputWidth = (UINT)dst_w;
    content.OutputHeight = (UINT)dst_h;
    content.Usage = D3D11_VIDEO_USAGE_OPTIMAL_SPEED;

    if (FAILED(s->video_dev->CreateVideoProcessorEnumerator(&content, &s->vp_enum)))
        return false;
    if (FAILED(s->video_dev->CreateVideoProcessor(s->vp_enum, 0, &s->vp)))
        return false;

    s->vp_src_w = src_w;
    s->vp_src_h = src_h;
    s->vp_dst_w = dst_w;
    s->vp_dst_h = dst_h;
    s->vp_state_dirty = true;
    return true;
}

static bool ensure_nv12_target(souris_d3d11_scaler *s, int dst_w, int dst_h) {    if (s->nv12_tex && s->nv12_pov && s->nv12_w == dst_w && s->nv12_h == dst_h)
        return true;

    safe_release(s->nv12_pov);
    safe_release(s->nv12_tex);

    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = (UINT)dst_w;
    desc.Height = (UINT)dst_h;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_NV12;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags = 0;

    if (FAILED(s->device->CreateTexture2D(&desc, nullptr, &s->nv12_tex)))
        return false;

    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC pov_desc = {};
    pov_desc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    pov_desc.Texture2D.MipSlice = 0;
    if (FAILED(s->video_dev->CreateVideoProcessorOutputView(s->nv12_tex, s->vp_enum, &pov_desc, &s->nv12_pov)))
        return false;

    s->nv12_w = dst_w;
    s->nv12_h = dst_h;
    return true;
}

static bool ensure_p010_target(souris_d3d11_scaler *s, int dst_w, int dst_h) {
    if (s->p010_tex && s->p010_pov && s->p010_w == dst_w && s->p010_h == dst_h)
        return true;

    safe_release(s->p010_pov);
    safe_release(s->p010_tex);

    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = (UINT)dst_w;
    desc.Height = (UINT)dst_h;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_P010;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags = 0;

    if (FAILED(s->device->CreateTexture2D(&desc, nullptr, &s->p010_tex)))
        return false;

    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC pov_desc = {};
    pov_desc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    pov_desc.Texture2D.MipSlice = 0;
    if (FAILED(s->video_dev->CreateVideoProcessorOutputView(s->p010_tex, s->vp_enum, &pov_desc, &s->p010_pov)))
        return false;

    s->p010_w = dst_w;
    s->p010_h = dst_h;
    return true;
}

static ID3D11ShaderResourceView* get_src_srv(souris_d3d11_scaler *s, ID3D11Texture2D *src_tex, const D3D11_TEXTURE2D_DESC &src_desc, bool *owns_srv) {
    *owns_srv = false;
    if (src_desc.BindFlags & D3D11_BIND_SHADER_RESOURCE) {
        for (int i = 0; i < SOURIS_VIEW_CACHE_SIZE; ++i) {
            const SrvCacheEntry &e = s->srv_cache[i];
            if (e.tex == src_tex && e.srv &&
                e.width == src_desc.Width && e.height == src_desc.Height && e.fmt == src_desc.Format) {
                return e.srv;
            }
        }
        ID3D11ShaderResourceView *srv = nullptr;
        if (SUCCEEDED(s->device->CreateShaderResourceView(src_tex, nullptr, &srv))) {
            SrvCacheEntry &slot = s->srv_cache[s->srv_cache_next];
            safe_release(slot.srv);
            safe_release(slot.tex);
            slot.tex = src_tex;
            slot.tex->AddRef();
            slot.srv = srv;
            slot.width = src_desc.Width;
            slot.height = src_desc.Height;
            slot.fmt = src_desc.Format;
            s->srv_cache_next = (s->srv_cache_next + 1) % SOURIS_VIEW_CACHE_SIZE;
            return srv;
        }
    }

    /* Copy into an SRV-capable texture */
    if (!s->src_copy_tex || s->src_copy_w != (int)src_desc.Width || s->src_copy_h != (int)src_desc.Height || s->src_copy_fmt != src_desc.Format) {
        safe_release(s->src_copy_srv);
        safe_release(s->src_copy_tex);

        D3D11_TEXTURE2D_DESC copy_desc = src_desc;
        copy_desc.Usage = D3D11_USAGE_DEFAULT;
        copy_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        copy_desc.CPUAccessFlags = 0;
        copy_desc.MiscFlags = 0;

        if (FAILED(s->device->CreateTexture2D(&copy_desc, nullptr, &s->src_copy_tex)))
            return nullptr;
        if (FAILED(s->device->CreateShaderResourceView(s->src_copy_tex, nullptr, &s->src_copy_srv)))
            return nullptr;

        s->src_copy_w = (int)src_desc.Width;
        s->src_copy_h = (int)src_desc.Height;
        s->src_copy_fmt = src_desc.Format;
    }

    s->context->CopyResource(s->src_copy_tex, src_tex);
    return s->src_copy_srv;
}

static void draw_fullscreen_pass(souris_d3d11_scaler *s, ID3D11PixelShader *ps, ID3D11ShaderResourceView *srv, ID3D11RenderTargetView *rtv, int dst_w, int dst_h) {
    D3D11_VIEWPORT vp = {};
    vp.Width = (FLOAT)dst_w;
    vp.Height = (FLOAT)dst_h;
    vp.MaxDepth = 1.0f;

    ID3D11SamplerState *samplers[2] = { s->linear_sampler, s->point_sampler };
    s->context->IASetInputLayout(nullptr);
    s->context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    s->context->VSSetShader(s->vs, nullptr, 0);
    s->context->PSSetShader(ps, nullptr, 0);
    s->context->PSSetConstantBuffers(0, 1, &s->cb);
    s->context->PSSetSamplers(0, 2, samplers);
    s->context->PSSetShaderResources(0, 1, &srv);
    s->context->RSSetViewports(1, &vp);
    s->context->OMSetRenderTargets(1, &rtv, nullptr);
    s->context->Draw(3, 0);

    ID3D11ShaderResourceView *null_srv[1] = { nullptr };
    ID3D11RenderTargetView *null_rtv[1] = { nullptr };
    s->context->PSSetShaderResources(0, 1, null_srv);
    s->context->OMSetRenderTargets(1, null_rtv, nullptr);
}

static ID3D11Texture2D* convert_via_video_processor(souris_d3d11_scaler *s, ID3D11Texture2D *in_tex, int in_w, int in_h, int out_w, int out_h, souris_d3d11_output_format out_fmt) {
    if (!ensure_video_processor(s, in_w, in_h, out_w, out_h))
        return nullptr;

    ID3D11VideoProcessorOutputView *pov = nullptr;
    ID3D11Texture2D *out_tex = nullptr;

    if (out_fmt == SOURIS_D3D11_OUTPUT_NV12 || out_fmt == SOURIS_D3D11_OUTPUT_P010) {
        if (out_fmt == SOURIS_D3D11_OUTPUT_P010) {
            if (!ensure_p010_target(s, out_w, out_h))
                return nullptr;
            pov = s->p010_pov;
            out_tex = s->p010_tex;
        } else {
            if (!ensure_nv12_target(s, out_w, out_h))
                return nullptr;
            pov = s->nv12_pov;
            out_tex = s->nv12_tex;
        }
    } else {
        if (!ensure_bgra_targets(s, out_w, out_h))
            return nullptr;
        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC pov_desc = {};
        pov_desc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        if (FAILED(s->video_dev->CreateVideoProcessorOutputView(s->bgra_tex, s->vp_enum, &pov_desc, &pov)))
            return nullptr;
        out_tex = s->bgra_tex;
    }

    /* Multi-entry cache for input views: WGC rotates through 6 pool textures,
       so an 8-slot cache eliminates per-frame CreateVideoProcessorInputView. */
    ID3D11VideoProcessorInputView *input_view = nullptr;
    for (int i = 0; i < SOURIS_VIEW_CACHE_SIZE; ++i) {
        if (s->vp_input_cache[i].tex == in_tex && s->vp_input_cache[i].view) {
            input_view = s->vp_input_cache[i].view;
            break;
        }
    }
    if (!input_view) {
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC piv_desc = {};
        piv_desc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        if (FAILED(s->video_dev->CreateVideoProcessorInputView(in_tex, s->vp_enum, &piv_desc, &input_view))) {
            if (out_fmt == SOURIS_D3D11_OUTPUT_BGRA && pov) pov->Release();
            return nullptr;
        }
        VpInputCacheEntry &slot = s->vp_input_cache[s->vp_input_cache_next];
        safe_release(slot.view);
        safe_release(slot.tex);
        slot.tex = in_tex;
        slot.tex->AddRef();
        slot.view = input_view;
        s->vp_input_cache_next = (s->vp_input_cache_next + 1) % SOURIS_VIEW_CACHE_SIZE;
    }

    if (s->vp_state_dirty) {
        /* Honour full-range output (color_range=full) on the driver conversion. */
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE color_space = {};
        color_space.Usage = 0; /* playback */
        color_space.RGB_Range = s->full_range ? 0 : 1;
        color_space.YCbCr_Matrix = 1; /* BT.709 */
        color_space.Nominal_Range = s->full_range
            ? D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255
            : D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
        s->video_ctx->VideoProcessorSetOutputColorSpace(s->vp, &color_space);

        RECT src_rect = { 0, 0, in_w, in_h };
        RECT dst_rect = { 0, 0, out_w, out_h };
        s->video_ctx->VideoProcessorSetStreamSourceRect(s->vp, 0, TRUE, &src_rect);
        s->video_ctx->VideoProcessorSetStreamDestRect(s->vp, 0, TRUE, &dst_rect);
        s->vp_state_dirty = false;
    }

    D3D11_VIDEO_PROCESSOR_STREAM stream = {};
    stream.Enable = TRUE;
    stream.pInputSurface = input_view;

    HRESULT hr = s->video_ctx->VideoProcessorBlt(s->vp, pov, 0, 1, &stream);
    if (out_fmt == SOURIS_D3D11_OUTPUT_BGRA && pov)
        pov->Release();

    /* No Flush() here: the encoder runs on the same immediate context and
       ordering is guaranteed. Flushing every frame serializes the GPU. */
    return SUCCEEDED(hr) ? out_tex : nullptr;
}

static bool ensure_hash_targets(souris_d3d11_scaler *s) {
    if (s->hash_tex && s->hash_rtv && s->hash_staging)
        return true;

    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = 64;
    desc.Height = 40;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(s->device->CreateTexture2D(&desc, nullptr, &s->hash_tex)))
        return false;
    if (FAILED(s->device->CreateRenderTargetView(s->hash_tex, nullptr, &s->hash_rtv)))
        return false;

    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    if (FAILED(s->device->CreateTexture2D(&desc, nullptr, &s->hash_staging)))
        return false;
    return true;
}

extern "C" {

void souris_d3d11_scaler_set_color_range(souris_d3d11_scaler *s, bool full_range) {
    if (s && s->full_range != full_range) {
        s->full_range = full_range;
        s->vp_state_dirty = true;
    }
}

bool souris_d3d11_scaler_hash_texture(souris_d3d11_scaler *s, ID3D11Texture2D *src_tex, uint64_t *out_hash) {
    if (out_hash)
        *out_hash = 0;
    if (!s || !src_tex || !out_hash || !s->hlsl_ready)
        return false;

    D3D11_TEXTURE2D_DESC src_desc = {};
    src_tex->GetDesc(&src_desc);
    if (src_desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM &&
        src_desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM)
        return false;
    if (!ensure_hash_targets(s))
        return false;

    bool owns_srv = false;
    ID3D11ShaderResourceView *srv = get_src_srv(s, src_tex, src_desc, &owns_srv);
    if (!srv)
        return false;

    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (SUCCEEDED(s->context->Map(s->cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        ScalerCB *cb = (ScalerCB*)mapped.pData;
        cb->src_size[0] = (float)src_desc.Width;
        cb->src_size[1] = (float)src_desc.Height;
        cb->dst_size[0] = 64.0f;
        cb->dst_size[1] = 40.0f;
        cb->scaler_mode = 4; /* bilinear: cheap and stable for a fingerprint */
        cb->cas_sharpness = 0.0f;
        cb->pass_axis = 0;
        s->context->Unmap(s->cb, 0);
    }

    draw_fullscreen_pass(s, s->ps_scale, srv, s->hash_rtv, 64, 40);
    if (owns_srv)
        srv->Release();

    s->context->CopyResource(s->hash_staging, s->hash_tex);
    D3D11_MAPPED_SUBRESOURCE hash_map = {};
    if (FAILED(s->context->Map(s->hash_staging, 0, D3D11_MAP_READ, 0, &hash_map)))
        return false;

    uint64_t hash = 1469598103934665603ULL; /* FNV-1a 64 */
    const uint8_t *row = (const uint8_t*)hash_map.pData;
    for (int y = 0; y < 40; ++y) {
        const uint8_t *pixels = row + (size_t)y * hash_map.RowPitch;
        for (int x = 0; x < 64 * 4; ++x) {
            hash ^= pixels[x];
            hash *= 1099511628211ULL;
        }
    }
    s->context->Unmap(s->hash_staging, 0);
    *out_hash = hash;
    return true;
}

souris_d3d11_scaler* souris_d3d11_scaler_create(ID3D11Device *device, ID3D11DeviceContext *context) {
    if (!device || !context)
        return nullptr;

    auto *s = new (std::nothrow) souris_d3d11_scaler();
    if (!s)
        return nullptr;

    s->device = device;
    s->context = context;
    s->device->AddRef();
    s->context->AddRef();

    s->hlsl_ready = init_hlsl_pipeline(s);
    s->device->QueryInterface(__uuidof(ID3D11VideoDevice), (void**)&s->video_dev);
    s->context->QueryInterface(__uuidof(ID3D11VideoContext), (void**)&s->video_ctx);

    return s;
}

void souris_d3d11_scaler_destroy(souris_d3d11_scaler *s) {
    if (!s)
        return;

    safe_release(s->nv12_pov);
    safe_release(s->nv12_tex);
    safe_release(s->p010_pov);
    safe_release(s->p010_tex);
    clear_vp_input_cache(s);
    safe_release(s->vp);
    safe_release(s->vp_enum);
    safe_release(s->video_ctx);
    safe_release(s->video_dev);

    clear_srv_cache(s);

    safe_release(s->hash_staging);
    safe_release(s->hash_rtv);
    safe_release(s->hash_tex);

    safe_release(s->horiz_rtv);
    safe_release(s->horiz_srv);
    safe_release(s->horiz_tex);
    safe_release(s->cas_rtv);
    safe_release(s->cas_tex);
    safe_release(s->bgra_rtv);
    safe_release(s->bgra_srv);
    safe_release(s->bgra_tex);
    safe_release(s->src_copy_srv);
    safe_release(s->src_copy_tex);

    safe_release(s->point_sampler);
    safe_release(s->linear_sampler);
    safe_release(s->cb);
    safe_release(s->ps_cas);
    safe_release(s->ps_scale_sep);
    safe_release(s->ps_scale);
    safe_release(s->vs);

    safe_release(s->context);
    safe_release(s->device);
    delete s;
}

ID3D11Texture2D* souris_d3d11_scaler_process(
    souris_d3d11_scaler *s,
    ID3D11Texture2D *src_tex,
    int dst_w,
    int dst_h,
    souris_scaler_mode_t mode,
    float cas_sharpness,
    souris_d3d11_output_format out_fmt)
{
    if (!s || !src_tex)
        return nullptr;

    D3D11_TEXTURE2D_DESC src_desc = {};
    src_tex->GetDesc(&src_desc);
    const int src_w = (int)src_desc.Width;
    const int src_h = (int)src_desc.Height;
    if (src_w <= 0 || src_h <= 0)
        return nullptr;

    if (dst_w <= 0) dst_w = src_w;
    if (dst_h <= 0) dst_h = src_h;
    /* NV12 requires even dimensions */
    if (out_fmt == SOURIS_D3D11_OUTPUT_NV12 || out_fmt == SOURIS_D3D11_OUTPUT_P010) {
        dst_w = (dst_w + 1) & ~1;
        dst_h = (dst_h + 1) & ~1;
    }

    const souris_scaler_mode_t resolved = souris_scaler_resolve_mode(mode, src_w, src_h, dst_w, dst_h);

    /* Fast path: 1:1 native copy without CAS */
    if (src_w == dst_w && src_h == dst_h && cas_sharpness <= 0.001f) {
        if (out_fmt == SOURIS_D3D11_OUTPUT_BGRA) {
            if (!ensure_bgra_targets(s, dst_w, dst_h))
                return nullptr;
            s->context->CopyResource(s->bgra_tex, src_tex);
            return s->bgra_tex;
        }
        return convert_via_video_processor(s, src_tex, src_w, src_h, dst_w, dst_h, out_fmt);
    }

    ID3D11Texture2D *scaled_bgra = nullptr;

    if (s->hlsl_ready && ensure_bgra_targets(s, dst_w, dst_h)) {
        bool owns_srv = false;
        ID3D11ShaderResourceView *src_srv = get_src_srv(s, src_tex, src_desc, &owns_srv);
        if (src_srv) {
            if (src_w == dst_w && src_h == dst_h) {
                /* 1:1 native + CAS fast path: skip PS_Scale entirely and run CAS directly. */
                D3D11_MAPPED_SUBRESOURCE mapped = {};
                if (SUCCEEDED(s->context->Map(s->cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                    ScalerCB *cb = (ScalerCB*)mapped.pData;
                    cb->src_size[0] = (float)src_w;
                    cb->src_size[1] = (float)src_h;
                    cb->dst_size[0] = (float)dst_w;
                    cb->dst_size[1] = (float)dst_h;
                    cb->scaler_mode = (int)resolved;
                    cb->cas_sharpness = cas_sharpness;
                    cb->pass_axis = 0;
                    s->context->Unmap(s->cb, 0);
                }
                draw_fullscreen_pass(s, s->ps_cas, src_srv, s->cas_rtv, dst_w, dst_h);
                if (owns_srv)
                    src_srv->Release();
                scaled_bgra = s->cas_tex;
            } else if ((resolved == SOURIS_SCALER_LANCZOS || resolved == SOURIS_SCALER_BICUBIC) &&
                       ensure_horiz_target(s, dst_w, src_h)) {
                /* Separable 2-pass scaling (Horizontal then Vertical): ~6x fewer taps. */
                D3D11_MAPPED_SUBRESOURCE mapped = {};
                if (SUCCEEDED(s->context->Map(s->cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                    ScalerCB *cb = (ScalerCB*)mapped.pData;
                    cb->src_size[0] = (float)src_w;
                    cb->src_size[1] = (float)src_h;
                    cb->dst_size[0] = (float)dst_w;
                    cb->dst_size[1] = (float)src_h;
                    cb->scaler_mode = (int)resolved;
                    cb->cas_sharpness = cas_sharpness;
                    cb->pass_axis = 0;
                    s->context->Unmap(s->cb, 0);
                }
                draw_fullscreen_pass(s, s->ps_scale_sep, src_srv, s->horiz_rtv, dst_w, src_h);
                if (owns_srv)
                    src_srv->Release();

                if (SUCCEEDED(s->context->Map(s->cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                    ScalerCB *cb = (ScalerCB*)mapped.pData;
                    cb->src_size[0] = (float)dst_w;
                    cb->src_size[1] = (float)src_h;
                    cb->dst_size[0] = (float)dst_w;
                    cb->dst_size[1] = (float)dst_h;
                    cb->scaler_mode = (int)resolved;
                    cb->cas_sharpness = cas_sharpness;
                    cb->pass_axis = 1;
                    s->context->Unmap(s->cb, 0);
                }
                draw_fullscreen_pass(s, s->ps_scale_sep, s->horiz_srv, s->bgra_rtv, dst_w, dst_h);

                scaled_bgra = s->bgra_tex;
                if (cas_sharpness > 0.001f) {
                    draw_fullscreen_pass(s, s->ps_cas, s->bgra_srv, s->cas_rtv, dst_w, dst_h);
                    scaled_bgra = s->cas_tex;
                }
            } else {
                D3D11_MAPPED_SUBRESOURCE mapped = {};
                if (SUCCEEDED(s->context->Map(s->cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                    ScalerCB *cb = (ScalerCB*)mapped.pData;
                    cb->src_size[0] = (float)src_w;
                    cb->src_size[1] = (float)src_h;
                    cb->dst_size[0] = (float)dst_w;
                    cb->dst_size[1] = (float)dst_h;
                    cb->scaler_mode = (int)resolved;
                    cb->cas_sharpness = cas_sharpness;
                    cb->pass_axis = 0;
                    s->context->Unmap(s->cb, 0);
                }

                draw_fullscreen_pass(s, s->ps_scale, src_srv, s->bgra_rtv, dst_w, dst_h);
                if (owns_srv)
                    src_srv->Release();

                scaled_bgra = s->bgra_tex;
                if (cas_sharpness > 0.001f) {
                    draw_fullscreen_pass(s, s->ps_cas, s->bgra_srv, s->cas_rtv, dst_w, dst_h);
                    scaled_bgra = s->cas_tex;
                }
            }
        }
    }

    if (!scaled_bgra) {
        /* Fallback to ID3D11VideoProcessor scaling */
        return convert_via_video_processor(s, src_tex, src_w, src_h, dst_w, dst_h, out_fmt);
    }

    if (out_fmt == SOURIS_D3D11_OUTPUT_BGRA) {
        return scaled_bgra;
    }

    return convert_via_video_processor(s, scaled_bgra, dst_w, dst_h, dst_w, dst_h, out_fmt);
}

} // extern "C"

#endif // _WIN32
