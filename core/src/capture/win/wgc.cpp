// SourisGSR — Windows Graphics Capture backend (default on Windows 11).
//
// Captures individual windows (HWND) and monitors through
// Windows.Graphics.Capture (WinRT). Frames arrive as ID3D11Texture2D, so
// they can feed FFmpeg d3d11va/NVENC/AMF/QSV with zero CPU copies,
// mirroring the Linux zero-copy design.

#ifdef _WIN32

#include <windows.h>
#include <shobjidl_core.h>
#include <new>
#include <thread>
#include <mutex>
#include <atomic>
#include <utility>
#include <d3d11.h>
#include <d3d11_4.h>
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

    /* FrameArrived is delivered on a free-threaded worker. Copy into our
       private 3-slot D3D11 ring before closing Direct3D11CaptureFrame so
       WGC/DWM can never overwrite a texture slot while capture is reading it. */
    static constexpr int RING_SIZE = 3;
    std::mutex frame_mutex;
    ID3D11Texture2D *ring[RING_SIZE] = { nullptr, nullptr, nullptr };
    UINT ring_w = 0;
    UINT ring_h = 0;
    DXGI_FORMAT ring_fmt = DXGI_FORMAT_UNKNOWN;
    int latest_slot = -1;
    int acquired_slot = -1;
    std::atomic<uint64_t> published_frames{0};
    winrt::event_token frame_token{};
    bool frame_handler_attached = false;
    int target_fps = 60;
};

static void wgc_release_ring_locked(souris_wgc_session *s) {
    for (int i = 0; i < souris_wgc_session::RING_SIZE; ++i) {
        if (s->ring[i]) {
            s->ring[i]->Release();
            s->ring[i] = nullptr;
        }
    }
    s->ring_w = 0;
    s->ring_h = 0;
    s->ring_fmt = DXGI_FORMAT_UNKNOWN;
    s->latest_slot = -1;
    s->acquired_slot = -1;
}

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

/* Common initialization shared by the HWND/monitor and picker paths so the
   D3D11/WinRT setup only lives in one place. */
static bool wgc_create_device(souris_wgc_session *s) {
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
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
        return false;
    }
    winrt::com_ptr<ID3D11Multithread> multithread;
    if(SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(multithread.put()))) && multithread) {
        multithread->SetMultithreadProtected(TRUE);
    }
    winrt::com_ptr<IDXGIDevice> dxgi_dev;
    if(SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(dxgi_dev.put()))) && dxgi_dev) {
        dxgi_dev->SetGPUThreadPriority(7);
    }
    s->d3d_device = device;
    s->d3d_context = context;
    s->winrt_device = dxgi_to_winrt_device(device.get());
    return true;
}

static void wgc_publish_frame(souris_wgc_session *s) {
    try {
        Direct3D11CaptureFrame frame{nullptr};
        while (auto next = s->pool.TryGetNextFrame()) {
            if (frame)
                frame.Close();
            frame = std::move(next);
        }
        if (!frame)
            return;
        const auto content_size = frame.ContentSize();
        if (content_size.Width > 0 && content_size.Height > 0 &&
           (content_size.Width != s->last_size.Width || content_size.Height != s->last_size.Height)) {
            /* 6 buffers: capture copies into its own ring and releases the
               WGC texture immediately; the extra slots absorb GPU stalls. */
            s->pool.Recreate(s->winrt_device, DirectXPixelFormat::B8G8R8A8UIntNormalized, 6, content_size);
            s->last_size = content_size;
        }
        auto access = frame.Surface().as<Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
        winrt::com_ptr<ID3D11Texture2D> texture;
        winrt::check_hresult(access->GetInterface(IID_PPV_ARGS(texture.put())));
        D3D11_TEXTURE2D_DESC src_desc = {};
        texture->GetDesc(&src_desc);

        bool copied = false;
        {
            std::lock_guard<std::mutex> lock(s->frame_mutex);
            if (s->ring_w != src_desc.Width || s->ring_h != src_desc.Height || s->ring_fmt != src_desc.Format) {
                wgc_release_ring_locked(s);
                s->ring_w = src_desc.Width;
                s->ring_h = src_desc.Height;
                s->ring_fmt = src_desc.Format;
            }

            int write_slot = -1;
            for (int i = 0; i < souris_wgc_session::RING_SIZE; ++i) {
                if (i != s->latest_slot && i != s->acquired_slot) {
                    write_slot = i;
                    break;
                }
            }
            if (write_slot >= 0) {
                if (!s->ring[write_slot]) {
                    D3D11_TEXTURE2D_DESC dst_desc = {};
                    dst_desc.Width = src_desc.Width;
                    dst_desc.Height = src_desc.Height;
                    dst_desc.MipLevels = 1;
                    dst_desc.ArraySize = 1;
                    dst_desc.Format = src_desc.Format;
                    dst_desc.SampleDesc.Count = 1;
                    dst_desc.Usage = D3D11_USAGE_DEFAULT;
                    dst_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
                    (void)s->d3d_device->CreateTexture2D(&dst_desc, nullptr, &s->ring[write_slot]);
                }
                if (s->ring[write_slot]) {
                    s->d3d_context->CopyResource(s->ring[write_slot], texture.get());
                    /* Submit CopyResource to WDDM before Close() returns the
                       shared surface back to DWM. */
                    s->d3d_context->Flush();
                    s->latest_slot = write_slot;
                    copied = true;
                }
            }
        }
        frame.Close();
        if (copied)
            s->published_frames.fetch_add(1, std::memory_order_release);
    } catch (...) {
    }
}

static void wgc_attach_frame_handler(souris_wgc_session *s) {
    if (s->frame_handler_attached)
        return;
    try {
        s->frame_token = s->pool.FrameArrived([s](const Direct3D11CaptureFramePool &, const winrt::Windows::Foundation::IInspectable &) {
            wgc_publish_frame(s);
        });
        s->frame_handler_attached = true;
    } catch (...) {
    }
}

static bool wgc_init_from_item(souris_wgc_session *s, const GraphicsCaptureItem &item, int *out_width, int *out_height) {
    s->item = item;
    const auto size = s->item.Size();
    s->last_size = size;
    if(out_width)
        *out_width = size.Width;
    if(out_height)
        *out_height = size.Height;
    s->pool = Direct3D11CaptureFramePool::CreateFreeThreaded(
        s->winrt_device, DirectXPixelFormat::B8G8R8A8UIntNormalized,
        6, size);
    s->session = s->pool.CreateCaptureSession(s->item);
    wgc_attach_frame_handler(s);

    /* Disable yellow capture border on Windows 11 (best-effort) */
    try {
        if (winrt::Windows::Foundation::Metadata::ApiInformation::IsPropertyPresent(
                L"Windows.Graphics.Capture.GraphicsCaptureSession", L"IsBorderRequired")) {
            s->session.IsBorderRequired(false);
        }
    } catch (...) {}
    return true;
}

static souris_wgc_session* session_from_item(const GraphicsCaptureItem &item, int *out_width, int *out_height) {
    auto *s = new (std::nothrow) souris_wgc_session();
    if(!s)
        return nullptr;

    try {
        if(!wgc_create_device(s) || !wgc_init_from_item(s, item, out_width, out_height)) {
            delete s;
            return nullptr;
        }
    } catch(...) {
        delete s;
        return nullptr;
    }
    return s;
}

/* Helper top-level owner window for IInitializeWithWindow. Windows 11 centers
   the picker above its owner, so a real top-level HWND makes the native
   Screen/Window dialog open reliably above other windows. */
static const wchar_t *WGC_PICKER_OWNER_CLASS = L"SourisGSR_WGCPickerOwner";

static LRESULT CALLBACK wgc_picker_owner_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

static HWND create_picker_owner_window(void) {
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = wgc_picker_owner_proc;
    window_class.hInstance = instance;
    window_class.lpszClassName = WGC_PICKER_OWNER_CLASS;
    if(RegisterClassExW(&window_class) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return nullptr;

    const int screen_width = GetSystemMetrics(SM_CXSCREEN);
    const int screen_height = GetSystemMetrics(SM_CYSCREEN);
    HWND helper = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST, WGC_PICKER_OWNER_CLASS,
                           L"SourisGSR Screen Picker", WS_POPUP,
                           screen_width > 0 ? screen_width / 2 : 0,
                           screen_height > 0 ? screen_height / 2 : 0,
                           1, 1, nullptr, nullptr, instance, nullptr);
    if(!helper)
        return nullptr;

    /* Make the 1x1 owner virtually invisible while remaining a real,
       activatable top-level window so GraphicsCapturePicker opens reliably. */
    SetLayeredWindowAttributes(helper, 0, 1, LWA_ALPHA);

    /* The picker is modal above its owner. A hidden or SW_SHOWNA owner makes
       Windows 11 fail or open the dialog in the background, so show and
       activate it directly. */
    ShowWindow(helper, SW_SHOW);
    UpdateWindow(helper);
    SetWindowPos(helper, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    BringWindowToTop(helper);
    SetForegroundWindow(helper);
    return helper;
}

/* Exposed for the headless test: verifies the helper is visible and, when the
   session allows foreground changes, actually became foreground. */
extern "C" int souris_wgc_picker_owner_probe(int *out_visible, int *out_foreground) {
    if(out_visible)
        *out_visible = 0;
    if(out_foreground)
        *out_foreground = 0;

    AllowSetForegroundWindow(ASFW_ANY);
    HWND helper = create_picker_owner_window();
    if(!helper)
        return 0;

    const int visible = IsWindowVisible(helper) ? 1 : 0;
    const int foreground = GetForegroundWindow() == helper ? 1 : 0;
    if(out_visible)
        *out_visible = visible;
    if(out_foreground)
        *out_foreground = foreground;

    DestroyWindow(helper);
    return visible;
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
    GraphicsCaptureItem item{nullptr};

    try {
        if(hwnd != 0) {
            item = item_from_hwnd(reinterpret_cast<HWND>(static_cast<uintptr_t>(hwnd)));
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
            if(!ctx.found)
                return nullptr;
            item = item_from_monitor(ctx.found);
        }
    } catch(...) {
        return nullptr;
    }

    if(!item)
        return nullptr;
    return session_from_item(item, out_width, out_height);
}

/* Show the native Windows 11 Screen/Window picker and create a capture session
   for the item the user selects. PickSingleItemAsync requires an STA thread
   with a running message loop, so the picker runs on its own dedicated thread
   while this function waits for it. Returns nullptr when the user cancels or
   when the picker fails to open. */
souris_wgc_session* souris_wgc_session_create_from_picker_ex(unsigned long long owner_hwnd, int *out_width, int *out_height, int *out_result) {
    if(out_width)
        *out_width = 0;
    if(out_height)
        *out_height = 0;
    if(out_result)
        *out_result = SOURIS_WGC_PICKER_RESULT_FAILED;

    /* The caller thread also builds the D3D11/WinRT session, so it needs its
       own apartment initialized (the picker thread gets an STA below). */
    ensure_winrt_apartment();

    struct PickOutcome {
        GraphicsCaptureItem item{nullptr};
        bool canceled = false;
        bool timed_out = false;
        bool init_failed = false;
        bool owner_failed = false;
        HRESULT error = S_OK;
    };
    PickOutcome outcome;

    HWND owner = reinterpret_cast<HWND>(static_cast<uintptr_t>(owner_hwnd));
    const bool create_helper = owner == nullptr;

    std::thread picker_thread([&outcome, owner, create_helper]() {
        try {
            winrt::init_apartment(winrt::apartment_type::single_threaded);
        } catch(...) {
            outcome.init_failed = true;
            return;
        }

        HWND helper = nullptr;
        try {
            AllowSetForegroundWindow(ASFW_ANY);

            if(create_helper)
                helper = create_picker_owner_window();

            HWND dialog_owner = helper ? helper : owner;
            if(!dialog_owner)
                dialog_owner = GetForegroundWindow();
            if(!dialog_owner) {
                outcome.owner_failed = true;
                outcome.error = HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
                if(helper)
                    DestroyWindow(helper);
                try { winrt::uninit_apartment(); } catch(...) {}
                return;
            }

            /* Make sure the picker owner can be brought to the foreground and
               pump pending activation messages before initializing the picker. */
            BringWindowToTop(dialog_owner);
            SetForegroundWindow(dialog_owner);

            MSG priming_msg{};
            while(PeekMessageW(&priming_msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&priming_msg);
                DispatchMessageW(&priming_msg);
            }

            GraphicsCapturePicker picker{};
            auto initialize_with_window = picker.as<::IInitializeWithWindow>();
            winrt::check_hresult(initialize_with_window->Initialize(dialog_owner));

            auto async_op = picker.PickSingleItemAsync();
            const DWORD start = GetTickCount();
            while(async_op.Status() == winrt::Windows::Foundation::AsyncStatus::Started) {
                MSG msg;
                while(PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
                if(GetTickCount() - start >= 120000UL) {
                    outcome.timed_out = true;
                    try {
                        async_op.Cancel();
                    } catch(...) {}
                    break;
                }
                MsgWaitForMultipleObjects(0, nullptr, FALSE, 25, QS_ALLINPUT);
            }

            if(async_op.Status() == winrt::Windows::Foundation::AsyncStatus::Completed) {
                outcome.item = async_op.GetResults();
                if(!outcome.item)
                    outcome.error = E_UNEXPECTED;
            } else if(!outcome.timed_out) {
                if(async_op.Status() == winrt::Windows::Foundation::AsyncStatus::Error) {
                    try {
                        (void)async_op.GetResults();
                    } catch(const winrt::hresult_error &e) {
                        outcome.error = e.code();
                    } catch(...) {
                        outcome.error = E_FAIL;
                    }
                } else {
                    outcome.canceled = true;
                }
            }
        } catch(const winrt::hresult_error &e) {
            outcome.error = e.code();
        } catch(...) {
            outcome.error = E_FAIL;
        }

        if(helper)
            DestroyWindow(helper);

        try {
            winrt::uninit_apartment();
        } catch(...) {}
    });
    picker_thread.join();

    if(!outcome.item) {
        if(outcome.canceled) {
            if(out_result)
                *out_result = SOURIS_WGC_PICKER_RESULT_CANCELED;
            gsr_log(GSR_LOG_LEVEL_INFO, "souris_wgc: screen/window picker was canceled by the user");
        } else if(outcome.timed_out) {
            if(out_result)
                *out_result = SOURIS_WGC_PICKER_RESULT_TIMEOUT;
            gsr_log(GSR_LOG_LEVEL_ERROR, "souris_wgc: timed out waiting for screen/window picker selection");
        } else if(outcome.init_failed) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "souris_wgc: failed to initialize the picker STA apartment");
        } else if(outcome.owner_failed) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "souris_wgc: failed to create/activate the screen/window picker owner window");
        } else {
            gsr_log(GSR_LOG_LEVEL_ERROR, "souris_wgc: screen/window picker failed to return a capture item (hr=0x%08X)", (unsigned int)outcome.error);
        }
        return nullptr;
    }

    souris_wgc_session *s = session_from_item(outcome.item, out_width, out_height);
    if(!s) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "souris_wgc: failed to initialize capture from the picked screen/window");
        return nullptr;
    }

    if(out_result)
        *out_result = SOURIS_WGC_PICKER_RESULT_OK;
    return s;
}

souris_wgc_session* souris_wgc_session_create_from_picker(unsigned long long owner_hwnd, int *out_width, int *out_height) {
    return souris_wgc_session_create_from_picker_ex(owner_hwnd, out_width, out_height, nullptr);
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

void souris_wgc_session_set_min_update_interval(souris_wgc_session *s, int fps) {
    if(!s || !s->session)
        return;
    if (fps <= 0) fps = 60;
    s->target_fps = fps;
    try {
        if (winrt::Windows::Foundation::Metadata::ApiInformation::IsPropertyPresent(
                L"Windows.Graphics.Capture.GraphicsCaptureSession", L"MinUpdateInterval")) {
            /* Do not throttle WGC at 10000000LL / fps: a strict minimum equal to
               the DWM VSync period (16.67 ms at 60 Hz) aliases into 30 fps due
               to frame-arrival jitter. Let WGC deliver frames unthrottled and
               let the recorder's CFR/VFR clock pace encoding. */
            winrt::Windows::Foundation::TimeSpan interval{ 0 };
            s->session.MinUpdateInterval(interval);
        }
    } catch (...) {}
}

uint64_t souris_wgc_session_frame_id(souris_wgc_session *s) {
    return s ? s->published_frames.load(std::memory_order_acquire) : 0;
}

void* souris_wgc_session_get_device(souris_wgc_session *s) {
    return s ? s->d3d_device.get() : nullptr;
}

void* souris_wgc_session_get_context(souris_wgc_session *s) {
    return s ? s->d3d_context.get() : nullptr;
}

/* Current capture content size; may change when a window/monitor is resized. */
void souris_wgc_session_get_content_size(souris_wgc_session *s, int *out_width, int *out_height) {
    if(out_width)
        *out_width = s ? s->last_size.Width : 0;
    if(out_height)
        *out_height = s ? s->last_size.Height : 0;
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
    ID3D11Texture2D *texture = nullptr;
    {
        std::lock_guard<std::mutex> lock(s->frame_mutex);
        if (s->latest_slot >= 0 && s->latest_slot < souris_wgc_session::RING_SIZE) {
            texture = s->ring[s->latest_slot];
            if (texture) {
                s->acquired_slot = s->latest_slot;
                texture->AddRef();
            }
        }
    }
    return texture;
}

void souris_wgc_texture_release(void *texture) {
    if(texture)
        static_cast<IUnknown *>(texture)->Release();
}

void souris_wgc_session_destroy(souris_wgc_session *s) {
    if (!s)
        return;
    if (s->frame_handler_attached) {
        try {
            s->pool.FrameArrived(s->frame_token);
        } catch (...) {}
        s->frame_handler_attached = false;
    }
    {
        std::lock_guard<std::mutex> lock(s->frame_mutex);
        wgc_release_ring_locked(s);
    }
    delete s;
}

} // extern "C"

#endif // _WIN32
