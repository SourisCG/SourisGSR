#define _CRT_SECURE_NO_WARNINGS
#include "../../include/window/win32.h"
#include "../../include/log.h"

#if defined(_WIN32)

#include <windows.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define MAX_CACHED_MONITORS 16

typedef struct {
    char name[64];
    vec2i pos;
    vec2i size;
    bool is_primary;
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

    if (is_primary) {
        strncpy(entry->name, "screen", sizeof(entry->name) - 1);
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
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
        if (msg.message == WM_QUIT)
            return false;
    }
    return true;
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
        mon.monitor_identifier = (uint32_t)i;
        callback(&mon, userdata);
    }
}

static bool gsr_window_win32_get_monitor_hdr_info(const gsr_window *base, const char *monitor_name, gsr_monitor_hdr_info *hdr_info) {
    (void)base;
    (void)monitor_name;
    if (hdr_info) {
        memset(hdr_info, 0, sizeof(*hdr_info));
    }
    return false;
}

gsr_window* gsr_window_win32_create(void) {
    gsr_window_win32 *self = (gsr_window_win32*)calloc(1, sizeof(gsr_window_win32));
    if (!self) return NULL;

    self->base.destroy = gsr_window_win32_destroy;
    self->base.process_event = gsr_window_win32_process_event;
    self->base.get_event_data = NULL;
    self->base.get_display_server = gsr_window_win32_get_display_server;
    self->base.get_display = gsr_window_win32_get_display;
    self->base.get_window = gsr_window_win32_get_window;
    self->base.for_each_active_monitor_output_cached = gsr_window_win32_for_each_active_monitor_output_cached;
    self->base.get_monitor_hdr_info = gsr_window_win32_get_monitor_hdr_info;

    win32_update_monitors(self);
    return &self->base;
}

#endif /* _WIN32 */
