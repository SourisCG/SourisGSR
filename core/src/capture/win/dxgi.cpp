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
    IDXGIOutputDuplication *duplication = nullptr;
    ID3D11Texture2D *last_frame = nullptr;
    int width = 0;
    int height = 0;
};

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
    output1->Release();

    if(FAILED(hr)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "souris_dxgi: DuplicateOutput failed: 0x%08X", (unsigned int)hr);
        s->context->Release();
        s->device->Release();
        delete s;
        return nullptr;
    }

    DXGI_OUTDUPL_DESC dupl_desc;
    s->duplication->GetDesc(&dupl_desc);
    s->width = dupl_desc.ModeDesc.Width;
    s->height = dupl_desc.ModeDesc.Height;

    if(out_width) *out_width = s->width;
    if(out_height) *out_height = s->height;
    return s;
}

void* souris_dxgi_session_acquire(souris_dxgi_session *s, int timeout_ms) {
    if(!s || !s->duplication)
        return nullptr;
    if(s->last_frame) {
        s->last_frame->Release();
        s->last_frame = nullptr;
    }
    IDXGIResource *resource = nullptr;
    DXGI_OUTDUPL_FRAME_INFO info;
    HRESULT hr = s->duplication->AcquireNextFrame(timeout_ms, &info, &resource);
    if(hr == DXGI_ERROR_WAIT_TIMEOUT)
        return nullptr;
    if(FAILED(hr))
        return nullptr;
    ID3D11Texture2D *texture = nullptr;
    if(FAILED(resource->QueryInterface(__uuidof(ID3D11Texture2D), (void **)&texture))) {
        resource->Release();
        s->duplication->ReleaseFrame();
        return nullptr;
    }
    resource->Release();

    D3D11_TEXTURE2D_DESC desc;
    texture->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = 0;
    desc.MiscFlags = 0;

    ID3D11Texture2D *copy_tex = nullptr;
    if(SUCCEEDED(s->device->CreateTexture2D(&desc, nullptr, &copy_tex))) {
        s->context->CopyResource(copy_tex, texture);
        texture->Release();
        s->last_frame = copy_tex;
    } else {
        s->last_frame = texture;
    }
    s->duplication->ReleaseFrame();
    return s->last_frame;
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
    if(s->last_frame) s->last_frame->Release();
    if(s->duplication) s->duplication->Release();
    if(s->context) s->context->Release();
    if(s->device) s->device->Release();
    delete s;
}

} // extern "C"

#endif // _WIN32
