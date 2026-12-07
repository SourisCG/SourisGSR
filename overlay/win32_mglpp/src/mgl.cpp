#include <mgl/mgl.h>

#include "win32_internal.hpp"
#include "win32_utils.hpp"

#include <windows.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
#define DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 ((DPI_AWARENESS_CONTEXT)-4)
#endif

namespace {
    mgl_context context = {};
    int init_count = 0;
    bool connected_to_display_server = false;
    bool dpi_awareness_initialized = false;

    void initialize_dpi_awareness() {
        if(dpi_awareness_initialized)
            return;
        dpi_awareness_initialized = true;

        typedef BOOL (WINAPI *PFN_SetProcessDpiAwarenessContext)(DPI_AWARENESS_CONTEXT);
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if(user32) {
            PFN_SetProcessDpiAwarenessContext set_context =
                (PFN_SetProcessDpiAwarenessContext)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
            if(set_context && set_context(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
                return;
        }

        SetProcessDPIAware();
    }

    void initialize_context(mgl_window_system window_system) {
        memset(&context, 0, sizeof(context));
        context.window_system = window_system;
        context.display_server_is_wayland = false;
        context.connection = (mgl_connection)GetModuleHandleW(NULL);
        context.current_window = NULL;
        connected_to_display_server = true;
    }
}

extern "C" {

int mgl_init(mgl_window_system window_system) {
    ++init_count;
    if(init_count == 1) {
        initialize_dpi_awareness();
        initialize_context(window_system);
        if(mgl_gl_load(&context.gl) != 0) {
            --init_count;
            return -1;
        }
    }
    return 0;
}

int mgl_init_with_wayland_display(struct wl_display *dpy) {
    if(!dpy) {
        fprintf(stderr, "mgl error: mgl_init_with_wayland_display: dpy is NULL\n");
        return -1;
    }
    /* On Win32 there is no Wayland server; the display pointer is owned by the
       caller and ignored. This keeps the shared application startup path
       compiling and working. */
    return mgl_init(MGL_WINDOW_SYSTEM_WAYLAND);
}

void mgl_deinit(void) {
    if(init_count == 1) {
        mglwin::win32_shutdown();
        mglwin::text_engine_shutdown();
        mgl_gl_unload(&context.gl);
        memset(&context, 0, sizeof(context));
        connected_to_display_server = false;
    }

    if(init_count > 0)
        --init_count;
}

mgl_context* mgl_get_context(void) {
#ifndef NDEBUG
    if(init_count == 0) {
        fprintf(stderr, "mgl error: mgl_get_context was called before mgl_init\n");
        abort();
    }
#endif
    return &context;
}

bool mgl_is_connected_to_display_server(void) {
    return connected_to_display_server;
}

void mgl_ping_display_server(void) {
    connected_to_display_server = true;
}

}
