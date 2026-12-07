// SourisGSR — DXGI Desktop Duplication backend (fallback for monitors).

#ifdef _WIN32

#include <windows.h>
#include <new>
#include <d3d11.h>
#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <stdio.h>
#include <string.h>

extern "C" {
#include "../../../include/capture/win_capture.h"
#include "../../../include/log.h"
}

typedef HRESULT (WINAPI *souris_pfn_D3DCompile)(
    LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO *, ID3DInclude *,
    LPCSTR, LPCSTR, UINT, UINT, ID3DBlob **, ID3DBlob **);

static const char *SOURIS_DXGI_CURSOR_SHADER =
"cbuffer CursorParams : register(b0) { float4 dst_rect; float2 tex_size; float2 _pad; };\n"
"Texture2D<float4> CursorTex : register(t0);\n"
"SamplerState PointSampler : register(s0);\n"
"struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
"VSOut VS_Main(uint vid : SV_VertexID) {\n"
"  VSOut o;\n"
"  float2 uv = float2((vid << 1) & 2, vid & 2);\n"
"  float2 p = dst_rect.xy + uv * dst_rect.zw;\n"
"  o.pos = float4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);\n"
"  o.uv = uv; return o;\n"
"}\n"
"float4 PS_Main(VSOut i) : SV_Target { return CursorTex.SampleLevel(PointSampler, i.uv, 0); }\n";

struct souris_dxgi_session {
    ID3D11Device *device = nullptr;
    ID3D11DeviceContext *context = nullptr;
    IDXGIOutput1 *output1 = nullptr;
    IDXGIOutputDuplication *duplication = nullptr;
    ID3D11Texture2D *last_frame = nullptr;
    /* Reused copy target so we don't allocate a texture every frame. */
    ID3D11Texture2D *copy_tex = nullptr;
    ID3D11RenderTargetView *copy_rtv = nullptr;
    int copy_w = 0;
    int copy_h = 0;
    DXGI_FORMAT copy_fmt = DXGI_FORMAT_UNKNOWN;
    bool access_lost = false;
    int width = 0;
    int height = 0;
    int output_left = 0;
    int output_top = 0;
    int target_fps = 60;
    bool record_cursor = false;
    bool has_pointer_pos = false;
    int last_pointer_x = 0;
    int last_pointer_y = 0;
    bool last_pointer_visible = false;

    /* Cursor composition */
    bool cursor_ready = false;
    ID3D11VertexShader *cursor_vs = nullptr;
    ID3D11PixelShader *cursor_ps = nullptr;
    ID3D11SamplerState *cursor_sampler = nullptr;
    ID3D11BlendState *cursor_blend = nullptr;
    ID3D11Buffer *cursor_cb = nullptr;
    ID3D11Texture2D *cursor_tex = nullptr;
    ID3D11ShaderResourceView *cursor_srv = nullptr;
    int cursor_tex_w = 0;
    int cursor_tex_h = 0;
    DXGI_OUTDUPL_POINTER_SHAPE_INFO cursor_shape = {};
};

struct alignas(16) SourisCursorCB {
    float dst_rect[4];
    float tex_size[2];
    float pad[2];
};

static void dxgi_release_cursor(souris_dxgi_session *s) {
    if (s->cursor_srv) { s->cursor_srv->Release(); s->cursor_srv = nullptr; }
    if (s->cursor_tex) { s->cursor_tex->Release(); s->cursor_tex = nullptr; }
    if (s->cursor_cb) { s->cursor_cb->Release(); s->cursor_cb = nullptr; }
    if (s->cursor_blend) { s->cursor_blend->Release(); s->cursor_blend = nullptr; }
    if (s->cursor_sampler) { s->cursor_sampler->Release(); s->cursor_sampler = nullptr; }
    if (s->cursor_ps) { s->cursor_ps->Release(); s->cursor_ps = nullptr; }
    if (s->cursor_vs) { s->cursor_vs->Release(); s->cursor_vs = nullptr; }
}

static bool dxgi_init_cursor_pipeline(souris_dxgi_session *s) {
    if (s->cursor_ready)
        return true;

    HMODULE compiler = LoadLibraryExA("d3dcompiler_47.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!compiler)
        return false;
    souris_pfn_D3DCompile compile_fn = (souris_pfn_D3DCompile)GetProcAddress(compiler, "D3DCompile");
    if (!compile_fn) {
        FreeLibrary(compiler);
        return false;
    }

    ID3DBlob *vs_blob = nullptr;
    ID3DBlob *ps_blob = nullptr;
    ID3DBlob *error_blob = nullptr;
    const size_t len = strlen(SOURIS_DXGI_CURSOR_SHADER);
    HRESULT hr = compile_fn(SOURIS_DXGI_CURSOR_SHADER, len, "cursor.hlsl", nullptr, nullptr,
                            "VS_Main", "vs_5_0", 0, 0, &vs_blob, &error_blob);
    if (SUCCEEDED(hr)) {
        if (error_blob) { error_blob->Release(); error_blob = nullptr; }
        hr = compile_fn(SOURIS_DXGI_CURSOR_SHADER, len, "cursor.hlsl", nullptr, nullptr,
                        "PS_Main", "ps_5_0", 0, 0, &ps_blob, &error_blob);
    }
    if (error_blob) { error_blob->Release(); error_blob = nullptr; }
    if (FAILED(hr) || !vs_blob || !ps_blob) {
        if (vs_blob) vs_blob->Release();
        if (ps_blob) ps_blob->Release();
        FreeLibrary(compiler);
        return false;
    }

    /* Blob vtable lives in d3dcompiler_47.dll: create the shaders before
       unloading it. */
    hr = s->device->CreateVertexShader(vs_blob->GetBufferPointer(), vs_blob->GetBufferSize(), nullptr, &s->cursor_vs);
    if (SUCCEEDED(hr))
        hr = s->device->CreatePixelShader(ps_blob->GetBufferPointer(), ps_blob->GetBufferSize(), nullptr, &s->cursor_ps);
    vs_blob->Release();
    ps_blob->Release();
    FreeLibrary(compiler);
    if (FAILED(hr))
        return false;

    D3D11_SAMPLER_DESC samp = {};
    samp.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    samp.AddressU = samp.AddressV = samp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    if (FAILED(s->device->CreateSamplerState(&samp, &s->cursor_sampler)))
        return false;

    D3D11_BLEND_DESC blend = {};
    blend.RenderTarget[0].BlendEnable = TRUE;
    blend.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    blend.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(s->device->CreateBlendState(&blend, &s->cursor_blend)))
        return false;

    D3D11_BUFFER_DESC cb = {};
    cb.ByteWidth = sizeof(SourisCursorCB);
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(s->device->CreateBuffer(&cb, nullptr, &s->cursor_cb)))
        return false;

    s->cursor_ready = true;
    return true;
}

static bool dxgi_update_cursor_shape(souris_dxgi_session *s, const DXGI_OUTDUPL_FRAME_INFO &info) {
    if (!s->record_cursor || info.PointerShapeBufferSize == 0)
        return true;
    if (!dxgi_init_cursor_pipeline(s))
        return false;

    BYTE *shape_data = (BYTE*)malloc(info.PointerShapeBufferSize);
    if (!shape_data)
        return false;
    UINT required = 0;
    DXGI_OUTDUPL_POINTER_SHAPE_INFO shape = {};
    HRESULT hr = s->duplication->GetFramePointerShape(info.PointerShapeBufferSize, shape_data, &required, &shape);
    if (FAILED(hr) || shape.Type != DXGI_OUTDUPL_POINTER_SHAPE_TYPE_COLOR || shape.Width == 0 || shape.Height == 0) {
        free(shape_data);
        return false;
    }

    if (!s->cursor_tex || s->cursor_tex_w != (int)shape.Width || s->cursor_tex_h != (int)shape.Height) {
        if (s->cursor_srv) { s->cursor_srv->Release(); s->cursor_srv = nullptr; }
        if (s->cursor_tex) { s->cursor_tex->Release(); s->cursor_tex = nullptr; }
        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = shape.Width;
        desc.Height = shape.Height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(s->device->CreateTexture2D(&desc, nullptr, &s->cursor_tex)))
            return false;
        if (FAILED(s->device->CreateShaderResourceView(s->cursor_tex, nullptr, &s->cursor_srv)))
            return false;
        s->cursor_tex_w = (int)shape.Width;
        s->cursor_tex_h = (int)shape.Height;
    }

    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (SUCCEEDED(s->context->Map(s->cursor_tex, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        for (UINT y = 0; y < shape.Height; ++y) {
            memcpy((BYTE*)mapped.pData + (size_t)y * mapped.RowPitch,
                   shape_data + (size_t)y * shape.Pitch,
                   (size_t)shape.Width * 4);
        }
        s->context->Unmap(s->cursor_tex, 0);
    }
    s->cursor_shape = shape;
    free(shape_data);
    return true;
}

static void dxgi_compose_cursor(souris_dxgi_session *s, const DXGI_OUTDUPL_FRAME_INFO &info) {
    if (!s->record_cursor || !s->cursor_ready || !s->cursor_srv || !s->copy_tex || !s->copy_rtv)
        return;
    if (!info.PointerPosition.Visible)
        return;

    const int x = (int)info.PointerPosition.Position.x - s->output_left - (int)s->cursor_shape.HotSpot.x;
    const int y = (int)info.PointerPosition.Position.y - s->output_top - (int)s->cursor_shape.HotSpot.y;

    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (SUCCEEDED(s->context->Map(s->cursor_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        SourisCursorCB *cb = (SourisCursorCB*)mapped.pData;
        cb->dst_rect[0] = (float)x / (float)s->copy_w;
        cb->dst_rect[1] = (float)y / (float)s->copy_h;
        cb->dst_rect[2] = (float)s->cursor_tex_w / (float)s->copy_w;
        cb->dst_rect[3] = (float)s->cursor_tex_h / (float)s->copy_h;
        cb->tex_size[0] = (float)s->cursor_tex_w;
        cb->tex_size[1] = (float)s->cursor_tex_h;
        s->context->Unmap(s->cursor_cb, 0);
    }

    ID3D11RenderTargetView *rtv = s->copy_rtv;
    D3D11_VIEWPORT vp = {};
    vp.Width = (FLOAT)s->copy_w;
    vp.Height = (FLOAT)s->copy_h;
    vp.MaxDepth = 1.0f;
    const float blend_factor[4] = { 0, 0, 0, 0 };
    s->context->OMSetBlendState(s->cursor_blend, blend_factor, 0xffffffff);
    s->context->IASetInputLayout(nullptr);
    s->context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    s->context->VSSetShader(s->cursor_vs, nullptr, 0);
    s->context->PSSetShader(s->cursor_ps, nullptr, 0);
    s->context->PSSetConstantBuffers(0, 1, &s->cursor_cb);
    s->context->PSSetSamplers(0, 1, &s->cursor_sampler);
    s->context->PSSetShaderResources(0, 1, &s->cursor_srv);
    s->context->RSSetViewports(1, &vp);
    s->context->OMSetRenderTargets(1, &rtv, nullptr);
    s->context->Draw(3, 0);
    ID3D11ShaderResourceView *null_srv = nullptr;
    ID3D11RenderTargetView *null_rtv = nullptr;
    s->context->PSSetShaderResources(0, 1, &null_srv);
    s->context->OMSetRenderTargets(1, &null_rtv, nullptr);
    s->context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
}

static HRESULT souris_dxgi_recreate_duplication(souris_dxgi_session *s) {
    if(!s)
        return E_FAIL;
    if(s->duplication) {
        s->duplication->Release();
        s->duplication = nullptr;
    }
    if(!s->output1)
        return E_FAIL;
    return s->output1->DuplicateOutput(s->device, &s->duplication);
}

extern "C" {

souris_dxgi_session* souris_dxgi_session_create(int monitor_index, int *out_width, int *out_height) {
    auto *s = new (std::nothrow) souris_dxgi_session();
    if(!s)
        return nullptr;

    IDXGIFactory1 *factory = nullptr;
    HRESULT hr = CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory);
    if(FAILED(hr)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "souris_dxgi: CreateDXGIFactory1 failed: 0x%08X", (unsigned int)hr);
        delete s;
        return nullptr;
    }

    IDXGIAdapter1 *target_adapter = nullptr;
    IDXGIOutput *target_output = nullptr;
    int global_monitor_counter = 0;

    // Search across all adapters for the requested monitor index
    IDXGIAdapter1 *adapter = nullptr;
    for(UINT a = 0; factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; ++a) {
        IDXGIOutput *output = nullptr;
        for(UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; ++o) {
            if(global_monitor_counter == monitor_index) {
                target_adapter = adapter;
                target_output = output;
                break;
            }
            ++global_monitor_counter;
            output->Release();
        }
        if(target_output)
            break;
        adapter->Release();
    }
    factory->Release();

    if(!target_adapter || !target_output) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "souris_dxgi: monitor index %d not found across adapters", monitor_index);
        if(target_adapter) target_adapter->Release();
        if(target_output) target_output->Release();
        delete s;
        return nullptr;
    }

    // Must create device with D3D_DRIVER_TYPE_UNKNOWN when passing an explicit adapter
    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL chosen = D3D_FEATURE_LEVEL_11_0;
    hr = D3D11CreateDevice(target_adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                           D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
                           levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
                           &s->device, &chosen, &s->context);
    if(FAILED(hr)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "souris_dxgi: D3D11CreateDevice on adapter failed: 0x%08X", (unsigned int)hr);
        target_adapter->Release();
        target_output->Release();
        delete s;
        return nullptr;
    }
    {
        ID3D11Multithread *multithread = nullptr;
        if(SUCCEEDED(s->device->QueryInterface(__uuidof(ID3D11Multithread), (void **)&multithread)) && multithread) {
            multithread->SetMultithreadProtected(TRUE);
            multithread->Release();
        }
        IDXGIDevice *dxgi_dev = nullptr;
        if(SUCCEEDED(s->device->QueryInterface(__uuidof(IDXGIDevice), (void **)&dxgi_dev)) && dxgi_dev) {
            dxgi_dev->SetGPUThreadPriority(7);
            dxgi_dev->Release();
        }
    }
    target_adapter->Release();

    IDXGIOutput1 *output1 = nullptr;
    hr = target_output->QueryInterface(__uuidof(IDXGIOutput1), (void **)&output1);
    target_output->Release();

    if(FAILED(hr)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "souris_dxgi: QueryInterface IDXGIOutput1 failed: 0x%08X", (unsigned int)hr);
        s->context->Release();
        s->device->Release();
        delete s;
        return nullptr;
    }

    hr = output1->DuplicateOutput(s->device, &s->duplication);
    if(FAILED(hr)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "souris_dxgi: DuplicateOutput failed: 0x%08X", (unsigned int)hr);
        output1->Release();
        s->context->Release();
        s->device->Release();
        delete s;
        return nullptr;
    }

    /* Keep output1 so the duplication can be recreated after DXGI_ERROR_ACCESS_LOST. */
    s->output1 = output1;

    DXGI_OUTPUT_DESC output_desc;
    if (SUCCEEDED(output1->GetDesc(&output_desc))) {
        s->output_left = output_desc.DesktopCoordinates.left;
        s->output_top = output_desc.DesktopCoordinates.top;
    }

    DXGI_OUTDUPL_DESC dupl_desc;
    s->duplication->GetDesc(&dupl_desc);
    s->width = dupl_desc.ModeDesc.Width;
    s->height = dupl_desc.ModeDesc.Height;

    if(out_width) *out_width = s->width;
    if(out_height) *out_height = s->height;
    return s;
}

void souris_dxgi_session_set_target_fps(souris_dxgi_session *s, int fps) {
    if (s && fps > 0)
        s->target_fps = fps;
}

void souris_dxgi_session_set_cursor_enabled(souris_dxgi_session *s, bool enabled) {
    if (s)
        s->record_cursor = enabled;
}

void* souris_dxgi_session_acquire(souris_dxgi_session *s, int timeout_ms) {
    if(!s)
        return nullptr;

    if (timeout_ms < 0) {
        timeout_ms = 1000 / (s->target_fps > 0 ? s->target_fps : 60);
        if (timeout_ms < 1) timeout_ms = 1;
        if (timeout_ms > 50) timeout_ms = 50;
    }

    /* Release a fallback frame from the previous acquire (never the cached copy). */
    if(s->last_frame && s->last_frame != s->copy_tex) {
        s->last_frame->Release();
        s->last_frame = nullptr;
    }

    if(!s->duplication) {
        if(!s->access_lost)
            return nullptr;
        if(FAILED(souris_dxgi_recreate_duplication(s))) {
            s->access_lost = true;
            return nullptr;
        }
        s->access_lost = false;
    }

    IDXGIResource *resource = nullptr;
    DXGI_OUTDUPL_FRAME_INFO info = {};
    HRESULT hr = s->duplication->AcquireNextFrame(timeout_ms, &info, &resource);
    if(hr == DXGI_ERROR_WAIT_TIMEOUT)
        return nullptr;
    if(hr == DXGI_ERROR_ACCESS_LOST) {
        /* Desktop switch / display mode change: recreate on the next acquire. */
        s->access_lost = true;
        if(resource) resource->Release();
        s->duplication->Release();
        s->duplication = nullptr;
        return nullptr;
    }
    if(FAILED(hr)) {
        if(resource) resource->Release();
        return nullptr;
    }

    /* Nothing changed on screen and the pointer did not move: report no frame
       so -fm content doesn't re-encode static desktop. */
    const int pointer_x = info.PointerPosition.Position.x;
    const int pointer_y = info.PointerPosition.Position.y;
    const bool pointer_moved = info.PointerPosition.Visible &&
        (!s->has_pointer_pos || pointer_x != s->last_pointer_x || pointer_y != s->last_pointer_y ||
         !s->last_pointer_visible || info.PointerShapeBufferSize > 0);
    s->has_pointer_pos = true;
    s->last_pointer_x = pointer_x;
    s->last_pointer_y = pointer_y;
    s->last_pointer_visible = info.PointerPosition.Visible;

    if (info.LastPresentTime.QuadPart == 0 && info.AccumulatedFrames == 0 &&
        info.TotalMetadataBufferSize == 0 && !pointer_moved) {
        if (resource) resource->Release();
        s->duplication->ReleaseFrame();
        return nullptr;
    }

    ID3D11Texture2D *texture = nullptr;
    if(FAILED(resource->QueryInterface(__uuidof(ID3D11Texture2D), (void **)&texture))) {
        if (resource) resource->Release();
        s->duplication->ReleaseFrame();
        return nullptr;
    }
    if (resource) resource->Release();

    D3D11_TEXTURE2D_DESC desc;
    texture->GetDesc(&desc);

    /* Reuse the cached copy texture instead of creating one every frame. */
    if(!s->copy_tex || s->copy_w != (int)desc.Width || s->copy_h != (int)desc.Height || s->copy_fmt != desc.Format) {
        if(s->copy_tex) {
            if (s->copy_rtv) { s->copy_rtv->Release(); s->copy_rtv = nullptr; }
            s->copy_tex->Release();
            s->copy_tex = nullptr;
        }
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        desc.CPUAccessFlags = 0;
        desc.MiscFlags = 0;

        if(FAILED(s->device->CreateTexture2D(&desc, nullptr, &s->copy_tex))) {
            s->copy_tex = nullptr;
            s->copy_w = 0;
            s->copy_h = 0;
            s->copy_fmt = DXGI_FORMAT_UNKNOWN;
            s->last_frame = texture;
            s->duplication->ReleaseFrame();
            return s->last_frame;
        }

        s->copy_w = (int)desc.Width;
        s->copy_h = (int)desc.Height;
        s->copy_fmt = desc.Format;
        if (FAILED(s->device->CreateRenderTargetView(s->copy_tex, nullptr, &s->copy_rtv))) {
            s->copy_rtv = nullptr;
        }
    }

    s->context->CopyResource(s->copy_tex, texture);
    texture->Release();

    if (s->record_cursor) {
        dxgi_update_cursor_shape(s, info);
        dxgi_compose_cursor(s, info);
    }

    s->duplication->ReleaseFrame();

    s->last_frame = nullptr; /* copy_tex stays owned by the session */
    return s->copy_tex;
}

void* souris_dxgi_session_get_device(souris_dxgi_session *s) {
    return s ? s->device : nullptr;
}

void* souris_dxgi_session_get_context(souris_dxgi_session *s) {
    return s ? s->context : nullptr;
}

void souris_dxgi_frame_release(void *texture) {
    (void)texture;
}

void souris_dxgi_session_destroy(souris_dxgi_session *s) {
    if(!s)
        return;
    dxgi_release_cursor(s);
    if(s->last_frame && s->last_frame != s->copy_tex)
        s->last_frame->Release();
    if(s->copy_rtv) s->copy_rtv->Release();
    if(s->copy_tex) s->copy_tex->Release();
    if(s->duplication) s->duplication->Release();
    if(s->output1) s->output1->Release();
    if(s->context) s->context->Release();
    if(s->device) s->device->Release();
    delete s;
}

} // extern "C"

#endif // _WIN32
