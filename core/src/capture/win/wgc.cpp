// SourisGSR — Windows Graphics Capture backend (default on Windows 11).
//
// Captures individual windows (HWND) and monitors through
// Windows.Graphics.Capture (WinRT). Frames arrive as ID3D11Texture2D, so
// they can feed FFmpeg d3d11va/NVENC/AMF/QSV with zero CPU copies,
// mirroring the Linux zero-copy design.

#ifdef _WIN32

#include <windows.h>
#include <new>
#include <d3d11.h>
#include <dxgi1_6.h>

// C++/WinRT
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <windows.graphics.capture.interop.h>

extern "C" {
#include "../../../include/capture/win_capture.h"
#include "../../../include/log.h"
}

using namespace winrt::Windows::Graphics::Capture;
using namespace winrt::Windows::Graphics::DirectX;
using namespace winrt::Windows::Graphics::DirectX::Direct3D11;

struct souris_wgc_session {
    winrt::com_ptr<ID3D11Device> d3d_device;
    winrt::com_ptr<ID3D11DeviceContext> d3d_context;
    IDirect3DDevice winrt_device{nullptr};
    GraphicsCaptureItem item{nullptr};
    Direct3D11CaptureFramePool pool{nullptr};
    GraphicsCaptureSession session{nullptr};
    winrt::Windows::Graphics::SizeInt32 last_size{0, 0};
    bool started = false;
};

static void ensure_winrt_apartment(void) {
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
    } catch (const winrt::hresult_error &e) {
        /* RPC_E_CHANGED_MODE (0x80010106) means apartment is already initialized as STA/MTA */
        if (e.code().value != (HRESULT)0x80010106L) {
            gsr_log(GSR_LOG_LEVEL_DEBUG, "souris_wgc: init_apartment returned 0x%08X", (unsigned int)e.code().value);
        }
    } catch (...) {}
}

static IDirect3DDevice dxgi_to_winrt_device(ID3D11Device *d3d) {
    winrt::com_ptr<IDXGIDevice> dxgi;
    winrt::check_hresult(d3d->QueryInterface(IID_PPV_ARGS(dxgi.put())));
    winrt::com_ptr<IInspectable> inspectable;
    winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi.get(), inspectable.put()));
    return inspectable.as<IDirect3DDevice>();
}

static GraphicsCaptureItem item_from_hwnd(HWND hwnd) {
    auto factory = winrt::get_activation_factory<GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
    GraphicsCaptureItem item{nullptr};
    winrt::check_hresult(factory->CreateForWindow(
        hwnd, winrt::guid_of<ABI::Windows::Graphics::Capture::IGraphicsCaptureItem>(),
        reinterpret_cast<void **>(winrt::put_abi(item))));
    return item;
}

static GraphicsCaptureItem item_from_monitor(HMONITOR monitor) {
    auto factory = winrt::get_activation_factory<GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
    GraphicsCaptureItem item{nullptr};
    winrt::check_hresult(factory->CreateForMonitor(
        monitor, winrt::guid_of<ABI::Windows::Graphics::Capture::IGraphicsCaptureItem>(),
        reinterpret_cast<void **>(winrt::put_abi(item))));
    return item;
}

extern "C" {

int souris_wgc_is_supported(void) {
    ensure_winrt_apartment();
    try {
        bool supp = GraphicsCaptureSession::IsSupported();
        return supp ? 0 : -1;
    } catch (const winrt::hresult_error &e) {
        gsr_log(GSR_LOG_LEVEL_DEBUG, "souris_wgc: IsSupported threw 0x%08X", (unsigned int)e.code().value);
        return -1;
    } catch (...) {
        return -1;
    }
}

souris_wgc_session* souris_wgc_session_create(unsigned long long hwnd, int monitor_index, int *out_width, int *out_height) {
    ensure_winrt_apartment();
    auto *s = new (std::nothrow) souris_wgc_session();
    if(!s)
        return nullptr;

    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
#ifdef _DEBUG
    flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    winrt::com_ptr<ID3D11Device> device;
    winrt::com_ptr<ID3D11DeviceContext> context;
    D3D_FEATURE_LEVEL chosen = D3D_FEATURE_LEVEL_11_0;
    if(FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
                                levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
                                device.put(), &chosen, context.put()))) {
        delete s;
        return nullptr;
    }
    s->d3d_device = device;
    s->d3d_context = context;

    try {
        s->winrt_device = dxgi_to_winrt_device(device.get());
        if(hwnd != 0) {
            s->item = item_from_hwnd(reinterpret_cast<HWND>(hwnd));
        } else {
            struct Ctx { int want; int seen; HMONITOR found; };
            Ctx ctx{monitor_index, 0, nullptr};
            EnumDisplayMonitors(nullptr, nullptr,
                [](HMONITOR h, HDC, LPRECT, LPARAM p) -> BOOL {
                    auto *c = reinterpret_cast<Ctx *>(p);
                    if(c->seen == c->want) {
                        c->found = h;
                        return FALSE;
                    }
                    ++c->seen;
                    return TRUE;
                },
                reinterpret_cast<LPARAM>(&ctx));
            if(!ctx.found) {
                delete s;
                return nullptr;
            }
            s->item = item_from_monitor(ctx.found);
        }
        const auto size = s->item.Size();
        s->last_size = size;
        if(out_width)
            *out_width = size.Width;
        if(out_height)
            *out_height = size.Height;
        s->pool = Direct3D11CaptureFramePool::CreateFreeThreaded(
            s->winrt_device, DirectXPixelFormat::B8G8R8A8UIntNormalized,
            2, size);
        s->session = s->pool.CreateCaptureSession(s->item);

        /* Disable yellow capture border on Windows 11 (best-effort) */
        try {
            if (winrt::Windows::Foundation::Metadata::ApiInformation::IsPropertyPresent(
                    L"Windows.Graphics.Capture.GraphicsCaptureSession", L"IsBorderRequired")) {
                s->session.IsBorderRequired(false);
            }
        } catch (...) {}
    } catch(...) {
        delete s;
        return nullptr;
    }
    return s;
}

void souris_wgc_session_set_cursor_enabled(souris_wgc_session *s, bool enabled) {
    if(!s || !s->session)
        return;
    try {
        if (winrt::Windows::Foundation::Metadata::ApiInformation::IsPropertyPresent(
                L"Windows.Graphics.Capture.GraphicsCaptureSession", L"IsCursorCaptureEnabled")) {
            s->session.IsCursorCaptureEnabled(enabled);
        }
    } catch (...) {}
}

void* souris_wgc_session_get_device(souris_wgc_session *s) {
    return s ? s->d3d_device.get() : nullptr;
}

void* souris_wgc_session_get_context(souris_wgc_session *s) {
    return s ? s->d3d_context.get() : nullptr;
}

void souris_wgc_session_start(souris_wgc_session *s) {
    if(s && !s->started) {
        try {
            s->session.StartCapture();
            s->started = true;
        } catch(...) {}
    }
}

void* souris_wgc_session_acquire(souris_wgc_session *s) {
    if(!s || !s->started)
        return nullptr;
    try {
        auto frame = s->pool.TryGetNextFrame();
        if(!frame)
            return nullptr;
        const auto content_size = frame.ContentSize();
        if(content_size.Width > 0 && content_size.Height > 0 &&
           (content_size.Width != s->last_size.Width || content_size.Height != s->last_size.Height)) {
            s->pool.Recreate(s->winrt_device, DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, content_size);
            s->last_size = content_size;
        }
        auto access = frame.Surface().as<Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
        winrt::com_ptr<ID3D11Texture2D> texture;
        winrt::check_hresult(access->GetInterface(IID_PPV_ARGS(texture.put())));
        return texture.detach();
    } catch(...) {
        return nullptr;
    }
}

void souris_wgc_texture_release(void *texture) {
    if(texture)
        static_cast<IUnknown *>(texture)->Release();
}

void souris_wgc_session_destroy(souris_wgc_session *s) {
    delete s;
}

} // extern "C"

#endif // _WIN32
