#define _CRT_SECURE_NO_WARNINGS
#include "../../include/window/win32.h"
#include "../../include/log.h"

#if defined(_WIN32)

#define COBJMACROS
#include <windows.h>
#include <dxgi1_6.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define MAX_CACHED_MONITORS 16

typedef struct {
    char name[64];
    vec2i pos;
    vec2i size;
    bool is_primary;
    /* The index in the "\\\\.\\DISPLAY<n>" device name (0-based), or -1 if unknown */
    int display_index;
} win32_monitor_entry;

typedef struct {
    gsr_window base;
    win32_monitor_entry monitors[MAX_CACHED_MONITORS];
    int num_monitors;
} gsr_window_win32;

static BOOL CALLBACK enum_monitors_callback(HMONITOR hMonitor, HDC hdcMonitor, LPRECT lprcMonitor, LPARAM dwData) {
    (void)hdcMonitor;
    (void)lprcMonitor;
    gsr_window_win32 *self = (gsr_window_win32*)dwData;
    if (self->num_monitors >= MAX_CACHED_MONITORS)
        return FALSE;

    MONITORINFOEXA mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoA(hMonitor, (LPMONITORINFO)&mi))
        return TRUE;

    win32_monitor_entry *entry = &self->monitors[self->num_monitors];
    bool is_primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    entry->is_primary = is_primary;

    /* Parse the "\\\\.\\DISPLAY<n>" device name so the enumeration index,
       "monitor:N" and the DISPLAY number can all be matched consistently. */
    entry->display_index = -1;
    const char *display_digits = mi.szDevice;
    while (*display_digits && (*display_digits < '0' || *display_digits > '9'))
        ++display_digits;
    if (*display_digits) {
        const int display_number = atoi(display_digits);
        if (display_number > 0)
            entry->display_index = display_number - 1;
    }

    if (is_primary) {
        strncpy(entry->name, "screen", sizeof(entry->name) - 1);
        entry->name[sizeof(entry->name) - 1] = '\0';
    } else if (entry->display_index >= 0) {
        snprintf(entry->name, sizeof(entry->name), "monitor:%d", entry->display_index);
    } else {
        snprintf(entry->name, sizeof(entry->name), "monitor:%d", self->num_monitors);
    }

    entry->pos.x = mi.rcMonitor.left;
    entry->pos.y = mi.rcMonitor.top;
    entry->size.x = mi.rcMonitor.right - mi.rcMonitor.left;
    entry->size.y = mi.rcMonitor.bottom - mi.rcMonitor.top;

    self->num_monitors++;
    return TRUE;
}

static void win32_update_monitors(gsr_window_win32 *self) {
    self->num_monitors = 0;
    EnumDisplayMonitors(NULL, NULL, enum_monitors_callback, (LPARAM)self);
    if (self->num_monitors == 0) {
        /* Fallback if EnumDisplayMonitors returns nothing */
        win32_monitor_entry *entry = &self->monitors[0];
        strncpy(entry->name, "screen", sizeof(entry->name) - 1);
        entry->pos = (vec2i){0, 0};
        entry->size = (vec2i){GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        if (entry->size.x <= 0) entry->size.x = 1920;
        if (entry->size.y <= 0) entry->size.y = 1080;
        entry->is_primary = true;
        entry->display_index = -1;
        self->num_monitors = 1;
    }
}

static void gsr_window_win32_destroy(gsr_window *base) {
    if (!base) return;
    free(base);
}

static bool gsr_window_win32_process_event(gsr_window *base) {
    (void)base;
    MSG msg;
    bool processed_event = false;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
        /* Match the Wayland backend: WM_QUIT stops the process_event loop */
        if (msg.message == WM_QUIT)
            return false;

        TranslateMessage(&msg);
        DispatchMessageA(&msg);
        processed_event = true;
    }

    /* Only claim an event was processed when a message was actually dispatched.
       Returning true forever here makes "while(window_process_event())" spin. */
    return processed_event;
}

static gsr_display_server gsr_window_win32_get_display_server(void) {
    return GSR_DISPLAY_SERVER_WIN32;
}

static void* gsr_window_win32_get_display(gsr_window *base) {
    (void)base;
    return (void*)GetModuleHandle(NULL);
}

static void* gsr_window_win32_get_window(gsr_window *base) {
    (void)base;
    return NULL;
}

static void gsr_window_win32_for_each_active_monitor_output_cached(const gsr_window *base, active_monitor_callback callback, void *userdata) {
    if (!base || !callback) return;
    const gsr_window_win32 *self = (const gsr_window_win32*)base;

    for (int i = 0; i < self->num_monitors; ++i) {
        const win32_monitor_entry *entry = &self->monitors[i];
        gsr_monitor mon;
        memset(&mon, 0, sizeof(mon));
        mon.name = entry->name;
        mon.name_len = (int)strlen(entry->name);
        mon.pos = entry->pos;
        mon.size = entry->size;
        mon.logical_pos = entry->pos;
        mon.logical_size = entry->size;
        mon.connector_id = (uint32_t)i;
        mon.rotation = GSR_MONITOR_ROT_0;
        mon.monitor_identifier = entry->display_index >= 0 ? (uint32_t)entry->display_index : (uint32_t)i;
        callback(&mon, userdata);
    }
}

typedef struct {
    const char *name;
    int want_index;
    bool want_primary;
    bool want_device;
    char device[64];
    int seen;
    bool found;
    int index;
    RECT rect;
    bool have_first;
    int first_index;
    RECT first_rect;
} win32_hdr_monitor_lookup;

static BOOL CALLBACK win32_hdr_monitor_lookup_cb(HMONITOR hMonitor, HDC hdcMonitor, LPRECT lprcMonitor, LPARAM dwData) {
    (void)hdcMonitor;
    (void)lprcMonitor;
    win32_hdr_monitor_lookup *lookup = (win32_hdr_monitor_lookup*)dwData;

    MONITORINFOEXA mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoA(hMonitor, (LPMONITORINFO)&mi))
        return TRUE;

    const bool is_primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    if (!lookup->have_first) {
        lookup->have_first = true;
        lookup->first_index = lookup->seen;
        lookup->first_rect = mi.rcMonitor;
    }

    bool matches = false;
    if (lookup->want_primary)
        matches = is_primary;
    else if (lookup->want_device)
        matches = lstrcmpiA(mi.szDevice, lookup->device) == 0;
    else if (lookup->want_index >= 0)
        matches = lookup->seen == lookup->want_index;

    if (matches) {
        lookup->found = true;
        lookup->index = lookup->seen;
        lookup->rect = mi.rcMonitor;
        return FALSE;
    }

    ++lookup->seen;
    return TRUE;
}

/* Local GUIDs so win32.c can be linked into tests that don't link dxguid. */
static const GUID SOURIS_IID_IDXGIFactory1 = {0x770aae78, 0xf26f, 0x4dba, {0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87}};
static const GUID SOURIS_IID_IDXGIOutput6  = {0x068346e8, 0xaaec, 0x4b84, {0xad, 0xd7, 0x13, 0x7f, 0x51, 0x3f, 0x77, 0xa1}};

typedef HRESULT (WINAPI *PFN_CreateDXGIFactory1)(REFIID riid, void **ppFactory);

/* Best-effort HDR metadata lookup for a monitor using DXGI 1.6. Falls back to
   false (SDR) on systems/adapters that don't expose IDXGIOutput6 or are not in
   the HDR (PQ / Rec.2020) color space. DXGI is loaded dynamically because this
   file is also linked into tests that don't link dxgi/dxguid. */
static bool gsr_window_win32_get_monitor_hdr_info(const gsr_window *base, const char *monitor_name, gsr_monitor_hdr_info *hdr_info) {
    (void)base;
    if (hdr_info)
        memset(hdr_info, 0, sizeof(*hdr_info));
    if (!hdr_info)
        return false;

    win32_hdr_monitor_lookup lookup;
    memset(&lookup, 0, sizeof(lookup));
    lookup.want_index = -1;

    const char *name = monitor_name ? monitor_name : "";
    if (name[0] == '\0' || lstrcmpiA(name, "screen") == 0) {
        lookup.want_primary = true;
    } else if (strncmp(name, "monitor:", 8) == 0 && name[8] != '\0') {
        lookup.want_index = atoi(name + 8);
    } else if (strncmp(name, "\\\\.\\DISPLAY", 11) == 0) {
        lookup.want_device = true;
        snprintf(lookup.device, sizeof(lookup.device), "%s", name);
    } else {
        lookup.want_device = true;
        snprintf(lookup.device, sizeof(lookup.device), "%s", name);
    }

    EnumDisplayMonitors(NULL, NULL, win32_hdr_monitor_lookup_cb, (LPARAM)&lookup);
    if (!lookup.found) {
        if (!lookup.have_first)
            return false;
        lookup.index = lookup.first_index;
        lookup.rect = lookup.first_rect;
    }

    HMODULE dxgi_lib = LoadLibraryExA("dxgi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dxgi_lib)
        return false;
    PFN_CreateDXGIFactory1 create_dxgi_factory1 = (PFN_CreateDXGIFactory1)GetProcAddress(dxgi_lib, "CreateDXGIFactory1");
    if (!create_dxgi_factory1) {
        FreeLibrary(dxgi_lib);
        return false;
    }

    IDXGIFactory1 *factory = NULL;
    if (FAILED(create_dxgi_factory1(&SOURIS_IID_IDXGIFactory1, (void**)&factory)) || !factory) {
        FreeLibrary(dxgi_lib);
        return false;
    }

    bool found_hdr = false;
    for (UINT adapter_index = 0; !found_hdr; ++adapter_index) {
        IDXGIAdapter1 *adapter = NULL;
        const HRESULT adapter_result = IDXGIFactory1_EnumAdapters1(factory, adapter_index, &adapter);
        if (adapter_result == DXGI_ERROR_NOT_FOUND || !adapter)
            break;
        if (FAILED(adapter_result)) {
            IDXGIAdapter1_Release(adapter);
            break;
        }

        for (UINT output_index = 0; !found_hdr; ++output_index) {
            IDXGIOutput *output = NULL;
            const HRESULT output_result = IDXGIAdapter_EnumOutputs((IDXGIAdapter*)adapter, output_index, &output);
            if (output_result == DXGI_ERROR_NOT_FOUND || !output)
                break;
            if (FAILED(output_result)) {
                IDXGIOutput_Release(output);
                break;
            }

            DXGI_OUTPUT_DESC output_desc;
            memset(&output_desc, 0, sizeof(output_desc));
            if (SUCCEEDED(IDXGIOutput_GetDesc(output, &output_desc)) && EqualRect(&output_desc.DesktopCoordinates, &lookup.rect)) {
                IDXGIOutput6 *output6 = NULL;
                if (SUCCEEDED(IDXGIOutput_QueryInterface(output, &SOURIS_IID_IDXGIOutput6, (void**)&output6)) && output6) {
                    DXGI_OUTPUT_DESC1 output_desc1;
                    memset(&output_desc1, 0, sizeof(output_desc1));
                    if (SUCCEEDED(IDXGIOutput6_GetDesc1(output6, &output_desc1)) &&
                       output_desc1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020) {
                        hdr_info->max_peak_luminance = output_desc1.MaxLuminance;
                        /* DXGI doesn't expose the SDR white level in nits; use the Windows default. */
                        hdr_info->sdr_white_luminance = 80.0f;
                        hdr_info->primaries.red_x = output_desc1.RedPrimary[0];
                        hdr_info->primaries.red_y = output_desc1.RedPrimary[1];
                        hdr_info->primaries.green_x = output_desc1.GreenPrimary[0];
                        hdr_info->primaries.green_y = output_desc1.GreenPrimary[1];
                        hdr_info->primaries.blue_x = output_desc1.BluePrimary[0];
                        hdr_info->primaries.blue_y = output_desc1.BluePrimary[1];
                        hdr_info->primaries.white_x = output_desc1.WhitePoint[0];
                        hdr_info->primaries.white_y = output_desc1.WhitePoint[1];
                        hdr_info->primaries_valid = true;
                        found_hdr = true;
                    }
                    IDXGIOutput6_Release(output6);
                }
            }
            IDXGIOutput_Release(output);
        }
        IDXGIAdapter1_Release(adapter);
    }

    IDXGIFactory1_Release(factory);
    FreeLibrary(dxgi_lib);
    if (!found_hdr)
        memset(hdr_info, 0, sizeof(*hdr_info));
    return found_hdr;
}

gsr_window* gsr_window_win32_create(void) {
    gsr_window_win32 *self = (gsr_window_win32*)calloc(1, sizeof(gsr_window_win32));
    if (!self) return NULL;

    self->base.destroy = gsr_window_win32_destroy;
    self->base.process_event = gsr_window_win32_process_event;
    self->base.get_display_server = gsr_window_win32_get_display_server;
    self->base.get_display = gsr_window_win32_get_display;
    self->base.get_window = gsr_window_win32_get_window;
    self->base.for_each_active_monitor_output_cached = gsr_window_win32_for_each_active_monitor_output_cached;
    self->base.get_monitor_hdr_info = gsr_window_win32_get_monitor_hdr_info;

    win32_update_monitors(self);
    return &self->base;
}

#endif /* _WIN32 */
