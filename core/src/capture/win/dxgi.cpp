// SourisGSR — DXGI Desktop Duplication backend (fallback for monitors).

#ifdef _WIN32

#include <windows.h>
#include <new>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <stdio.h>

extern "C" {
#include "../../../include/capture/win_capture.h"
#include "../../../include/log.h"
}

struct souris_dxgi_session {
    ID3D11Device *device = nullptr;
    ID3D11DeviceContext *context = nullptr;
    IDXGIOutput1 *output1 = nullptr;
    IDXGIOutputDuplication *duplication = nullptr;
    ID3D11Texture2D *last_frame = nullptr;
    /* Reused copy target so we don't allocate a texture every frame. */
    ID3D11Texture2D *copy_tex = nullptr;
    int copy_w = 0;
    int copy_h = 0;
    DXGI_FORMAT copy_fmt = DXGI_FORMAT_UNKNOWN;
    bool access_lost = false;
    int width = 0;
    int height = 0;
};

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
    hr = D3D11CreateDevice(target_adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0,
                           levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
                           &s->device, &chosen, &s->context);
    if(FAILED(hr)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "souris_dxgi: D3D11CreateDevice on adapter failed: 0x%08X", (unsigned int)hr);
        target_adapter->Release();
        target_output->Release();
        delete s;
        return nullptr;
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

    DXGI_OUTDUPL_DESC dupl_desc;
    s->duplication->GetDesc(&dupl_desc);
    s->width = dupl_desc.ModeDesc.Width;
    s->height = dupl_desc.ModeDesc.Height;

    if(out_width) *out_width = s->width;
    if(out_height) *out_height = s->height;
    return s;
}

void* souris_dxgi_session_acquire(souris_dxgi_session *s, int timeout_ms) {
    if(!s)
        return nullptr;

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
    DXGI_OUTDUPL_FRAME_INFO info;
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

    ID3D11Texture2D *texture = nullptr;
    if(FAILED(resource->QueryInterface(__uuidof(ID3D11Texture2D), (void **)&texture))) {
        resource->Release();
        s->duplication->ReleaseFrame();
        return nullptr;
    }
    resource->Release();

    D3D11_TEXTURE2D_DESC desc;
    texture->GetDesc(&desc);

    /* Reuse the cached copy texture instead of creating one every frame. */
    if(!s->copy_tex || s->copy_w != (int)desc.Width || s->copy_h != (int)desc.Height || s->copy_fmt != desc.Format) {
        if(s->copy_tex) {
            s->copy_tex->Release();
            s->copy_tex = nullptr;
        }
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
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
    }

    s->context->CopyResource(s->copy_tex, texture);
    texture->Release();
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
    if(s->last_frame && s->last_frame != s->copy_tex)
        s->last_frame->Release();
    if(s->copy_tex) s->copy_tex->Release();
    if(s->duplication) s->duplication->Release();
    if(s->output1) s->output1->Release();
    if(s->context) s->context->Release();
    if(s->device) s->device->Release();
    delete s;
}

} // extern "C"

#endif // _WIN32
