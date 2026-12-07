#include "../../include/recorder/windowing.h"
#include "../../include/recorder/error.h"
#include "../../include/window/wayland.h"
#if defined(_WIN32)
#include "../../include/window/win32.h"
#endif
#include "../../include/utils.h"
#include "../../include/log.h"

#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#if defined(_WIN32)
#define COBJMACROS
#include <windows.h>
#include <dxgi.h>
#define unsetenv(name) _putenv_s((name), "")
#endif

#if !defined(_WIN32)
static bool is_using_prime_run(void) {
    const char *prime_render_offload = getenv("__NV_PRIME_RENDER_OFFLOAD");
    return (prime_render_offload && strcmp(prime_render_offload, "1") == 0) || getenv("DRI_PRIME");
}

/* Prime run and similar options force rendering onto another gpu, but gpu screen recorder chooses
   which gpu to capture and encode on itself, depending on which gpu the monitor to capture is connected to */
static void disable_prime_run(void) {
    if(!is_using_prime_run())
        return;

    gsr_log(GSR_LOG_LEVEL_WARNING, "prime-run and similar options are not supported. GPU Screen Recorder automatically uses the gpu that the monitor to capture is connected to. Disabling prime-run");
    unsetenv("__NV_PRIME_RENDER_OFFLOAD");
    unsetenv("__NV_PRIME_RENDER_OFFLOAD_PROVIDER");
    unsetenv("__GLX_VENDOR_LIBRARY_NAME");
    unsetenv("__VK_LAYER_NV_optimus");
    unsetenv("DRI_PRIME");
}
#endif

bool monitor_capture_use_drm(const gsr_window *window, gsr_gpu_vendor vendor) {
#if defined(_WIN32)
    (void)window;
    (void)vendor;
    return false;
#else
    return gsr_window_get_display_server(window) == GSR_DISPLAY_SERVER_WAYLAND || vendor != GSR_GPU_VENDOR_NVIDIA;
#endif
}

int gsr_windowing_init(gsr_windowing *self, const gsr_windowing_params *params) {
    memset(self, 0, sizeof(*self));
    self->card_path_found = true;

#if defined(_WIN32)
    (void)params;
    self->window = gsr_window_win32_create();
    if(!self->window) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "failed to create win32 window backend");
        return GSR_ERROR_GENERIC;
    }
    return GSR_ERROR_OK;
#else
    (void)params;
    disable_prime_run();

    self->window = gsr_window_wayland_create();
    if(!self->window) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "failed to create wayland window");
        return GSR_ERROR_GENERIC;
    }

    return GSR_ERROR_OK;
#endif
}

#if !defined(_WIN32)
static void monitor_found_callback(const gsr_monitor *monitor, void *userdata) {
    (void)monitor;
    *(bool*)userdata = true;
}

/* Used when no monitor to capture is specified, to match the gpu that would be used when capturing the first monitor */
static bool get_first_monitor_card_path(const gsr_window *window, char *card_path) {
    gsr_dri_cards cards;
    gsr_dri_cards_get(&cards);

    for(int i = 0; i < cards.num_cards; ++i) {
        bool monitor_found = false;
        for_each_active_monitor_output(window, cards.paths[i], GSR_CONNECTION_DRM, monitor_found_callback, &monitor_found);
        if(monitor_found) {
            snprintf(card_path, GSR_DRI_CARD_PATH_MAX_SIZE, "%s", cards.paths[i]);
            return true;
        }
    }

    return false;
}

/* On x11 every monitor is part of one framebuffer on the gpu that the display server runs on, so the monitor gpu is only used on wayland */
static bool get_monitor_to_capture_card_path(const gsr_window *window, const gsr_windowing_params *params, char *card_path) {
    card_path[0] = '\0';
    if(gsr_window_get_display_server(window) != GSR_DISPLAY_SERVER_WAYLAND || !params->monitor_capture)
        return false;

    if(!params->monitor_to_capture || params->monitor_to_capture[0] == '\0')
        return get_first_monitor_card_path(window, card_path);

    if(!gsr_get_monitor_card_path(window, params->monitor_to_capture, card_path)) {
        gsr_log(GSR_LOG_LEVEL_WARNING, "failed to find the gpu that the monitor \"%s\" is connected to, using the display server gpu instead", params->monitor_to_capture);
        return false;
    }

    return true;
}
#endif /* !_WIN32 */

int gsr_windowing_load_egl(gsr_windowing *self, const gsr_windowing_params *params) {
#if defined(_WIN32)
    /* Windows uses the D3D11 capture/encode pipeline directly, so there is no
       OpenGL/EGL context to load (loading libEGL.dll would fail). We only need
       to know which GPU vendor to use for encoder selection. */
    (void)params;
    self->egl.window = self->window;
    self->egl.gpu_info.vendor = GSR_GPU_VENDOR_UNKNOWN;
    self->egl.gpu_info.gpu_version = 0;
    self->card_path_found = true;

    IDXGIFactory1 *factory = NULL;
    if (SUCCEEDED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void**)&factory)) && factory) {
        for (UINT adapter_index = 0; ; ++adapter_index) {
            IDXGIAdapter1 *adapter = NULL;
            const HRESULT adapter_result = IDXGIFactory1_EnumAdapters1(factory, adapter_index, &adapter);
            if (adapter_result == DXGI_ERROR_NOT_FOUND || !adapter)
                break;
            if (FAILED(adapter_result)) {
                IDXGIAdapter1_Release(adapter);
                break;
            }

            DXGI_ADAPTER_DESC1 adapter_desc;
            memset(&adapter_desc, 0, sizeof(adapter_desc));
            if (SUCCEEDED(IDXGIAdapter1_GetDesc1(adapter, &adapter_desc)) && !(adapter_desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
                switch (adapter_desc.VendorId) {
                    case 0x10DE:
                        self->egl.gpu_info.vendor = GSR_GPU_VENDOR_NVIDIA;
                        break;
                    case 0x1002:
                    case 0x1022:
                    case 0x15DD:
                        self->egl.gpu_info.vendor = GSR_GPU_VENDOR_AMD;
                        break;
                    case 0x8086:
                    case 0x8087:
                        self->egl.gpu_info.vendor = GSR_GPU_VENDOR_INTEL;
                        break;
                    default:
                        self->egl.gpu_info.vendor = GSR_GPU_VENDOR_UNKNOWN;
                        break;
                }
                self->egl.gpu_info.gpu_version = (int)adapter_desc.DeviceId;
                IDXGIAdapter1_Release(adapter);
                break;
            }

            IDXGIAdapter1_Release(adapter);
        }
        IDXGIFactory1_Release(factory);
    }

    if (self->egl.gpu_info.vendor == GSR_GPU_VENDOR_UNKNOWN)
        gsr_log(GSR_LOG_LEVEL_WARNING, "failed to detect the primary DXGI adapter vendor, using generic encoder selection");

    return GSR_ERROR_OK;
#else
    const bool monitor_to_capture_specified = params->monitor_to_capture && params->monitor_to_capture[0] != '\0';
    char monitor_card_path[GSR_DRI_CARD_PATH_MAX_SIZE];
    const bool monitor_card_path_found = get_monitor_to_capture_card_path(self->window, params, monitor_card_path);

    char monitor_render_path[128];
    const bool monitor_gpu_usable = monitor_card_path_found && gsr_card_path_get_render_path(monitor_card_path, monitor_render_path);
    if(!gsr_egl_load(&self->egl, self->window, params->monitor_capture, params->gl_debug, monitor_gpu_usable ? monitor_card_path : NULL)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "failed to load opengl");
        return GSR_ERROR_OPENGL_LOAD_FAILED;
    }
    self->egl_loaded = true;

    /* The monitor capture and the video encoder are gpu vendor specific and run on |card_path|, so it has to be the gpu that opengl runs on */
    if(self->egl.dri_card_path)
        snprintf(self->egl.card_path, sizeof(self->egl.card_path), "%s", self->egl.dri_card_path);
    else if(monitor_card_path_found)
        snprintf(self->egl.card_path, sizeof(self->egl.card_path), "%s", monitor_card_path);
    else
        self->egl.card_path[0] = '\0';

    if(monitor_card_path_found)
        snprintf(self->egl.kms_card_path, sizeof(self->egl.kms_card_path), "%s", monitor_card_path);
    else if(self->egl.card_path[0] != '\0')
        snprintf(self->egl.kms_card_path, sizeof(self->egl.kms_card_path), "%s", self->egl.card_path);
    else
        self->egl.kms_card_path[0] = '\0';

    if(self->egl.kms_card_path[0] == '\0' && monitor_capture_use_drm(self->window, self->egl.gpu_info.vendor))
        self->card_path_found = false;

    if(monitor_card_path_found && monitor_to_capture_specified && gsr_egl_uses_card(&self->egl, monitor_card_path))
        gsr_log(GSR_LOG_LEVEL_INFO, "the monitor \"%s\" is connected to %s, capturing and encoding on that gpu", params->monitor_to_capture, monitor_card_path);

    return GSR_ERROR_OK;
#endif
}

void gsr_windowing_deinit(gsr_windowing *self) {
    if(self->egl_loaded) {
        gsr_egl_unload(&self->egl);
        self->egl_loaded = false;
    }

    if(self->window) {
        gsr_window_destroy(self->window);
        self->window = NULL;
    }
}

bool gsr_windowing_is_wayland(const gsr_windowing *self) {
    return gsr_window_get_display_server(self->window) == GSR_DISPLAY_SERVER_WAYLAND;
}
