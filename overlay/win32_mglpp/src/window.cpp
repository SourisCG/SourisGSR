#include <mgl/window/window.h>
#include <mgl/window/event.h>
#include <mgl/mgl.h>
#include <mgl/graphics/texture.h>

#include "win32_utils.hpp"
#include "win32_internal.hpp"

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <new>
#include <string>
#include <vector>

#ifndef PFD_SUPPORT_COMPOSITION
#define PFD_SUPPORT_COMPOSITION 0x00000020
#endif

#ifndef DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
#define DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 ((DPI_AWARENESS_CONTEXT)-4)
#endif

namespace {

typedef BOOL (WINAPI *PFN_wglSwapIntervalEXT)(int);
typedef HGLRC (WINAPI *PFN_wglCreateContextAttribsARB)(HDC, HGLRC, const int *);

constexpr wchar_t WINDOW_CLASS_NAME[] = L"MglWin32WindowClass";

struct WindowImpl {
    HWND hwnd = NULL;
    HDC hdc = NULL;
    HGLRC hglrc = NULL;

    bool support_alpha = false;
    bool fullscreen = false;
    bool cursor_visible = true;
    bool topmost = false;
    bool overlapped = false;
    bool exit_requested = false;
    bool tracking_mouse_leave = false;
    bool in_size_move = false;
    bool gl_ready = false;

    RECT windowed_rect = {};
    mgl_vec2i min_size = {};
    mgl_vec2i max_size = {};
    std::wstring title;

    std::vector<std::string> monitor_names;
    std::deque<mgl_event> events;

    wchar_t pending_high_surrogate = 0;
    WPARAM prev_keycode = 0;
    bool key_was_released = true;
    double wheel_remainder = 0.0;

    bool layered = false;
    bool owns_gl_context = false;
    bool dumped_frame = false;
    int dump_counter = 0;
    unsigned int fbo = 0;
    unsigned int fbo_color_tex = 0;
    HDC layered_dc = NULL;
    HBITMAP layered_dib = NULL;
    HGDIOBJ layered_old_bmp = NULL;
    void *layered_bits = nullptr;
    int fbo_width = 0;
    int fbo_height = 0;
    mgl_window_type window_type = MGL_WINDOW_TYPE_NORMAL;

    PFN_wglSwapIntervalEXT swap_interval = NULL;
};

struct ZombieWindow {
    HWND hwnd = NULL;
    HDC hdc = NULL;
    HGLRC hglrc = NULL;
    bool is_root = false;
};

std::vector<ZombieWindow> zombies;
HGLRC share_root_context = NULL;
HDC share_root_hdc = NULL;
HWND share_root_hwnd = NULL;
bool window_class_registered = false;

LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

void ensure_window_class_registered() {
    if(window_class_registered)
        return;

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.style = CS_OWNDC | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = window_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    wc.hbrBackground = NULL;
    wc.lpszClassName = WINDOW_CLASS_NAME;

    ATOM atom = RegisterClassExW(&wc);
    if(atom || GetLastError() == ERROR_CLASS_ALREADY_EXISTS)
        window_class_registered = true;
}

mgl_key vk_to_mgl_key(UINT vk, LPARAM lparam) {
    const bool extended = (lparam & (1LL << 24)) != 0;

    if(vk >= 'A' && vk <= 'Z')
        return (mgl_key)(MGL_KEY_A + (int)(vk - 'A'));
    if(vk >= '0' && vk <= '9')
        return (mgl_key)(MGL_KEY_NUM0 + (int)(vk - '0'));

    if(vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9)
        return (mgl_key)(MGL_KEY_NUMPAD0 + (int)(vk - VK_NUMPAD0));

    if(vk >= VK_F1 && vk <= VK_F24)
        return (mgl_key)(MGL_KEY_F1 + (int)(vk - VK_F1));

    switch(vk) {
        case VK_ESCAPE:       return MGL_KEY_ESCAPE;
        case VK_LCONTROL:     return MGL_KEY_LCONTROL;
        case VK_RCONTROL:     return MGL_KEY_RCONTROL;
        case VK_LSHIFT:       return MGL_KEY_LSHIFT;
        case VK_RSHIFT:       return MGL_KEY_RSHIFT;
        case VK_LMENU:        return MGL_KEY_LALT;
        case VK_RMENU:        return MGL_KEY_RALT;
        case VK_LWIN:         return MGL_KEY_LSYSTEM;
        case VK_RWIN:         return MGL_KEY_RSYSTEM;
        case VK_APPS:         return MGL_KEY_MENU;
        case VK_OEM_1:        return MGL_KEY_SEMICOLON;
        case VK_OEM_PLUS:     return MGL_KEY_EQUAL;
        case VK_OEM_COMMA:    return MGL_KEY_COMMA;
        case VK_OEM_MINUS:    return MGL_KEY_HYPHEN;
        case VK_OEM_PERIOD:   return MGL_KEY_PERIOD;
        case VK_OEM_2:        return MGL_KEY_SLASH;
        case VK_OEM_3:        return MGL_KEY_TILDE;
        case VK_OEM_4:        return MGL_KEY_LBRACKET;
        case VK_OEM_5:        return MGL_KEY_BACKSLASH;
        case VK_OEM_6:        return MGL_KEY_RBRACKET;
        case VK_OEM_7:        return MGL_KEY_QUOTE;
        case VK_SPACE:        return MGL_KEY_SPACE;
        case VK_RETURN:       return extended ? MGL_KEY_NUMPAD_ENTER : MGL_KEY_ENTER;
        case VK_BACK:         return MGL_KEY_BACKSPACE;
        case VK_TAB:          return MGL_KEY_TAB;
        case VK_PRIOR:        return MGL_KEY_PAGEUP;
        case VK_NEXT:         return MGL_KEY_PAGEDOWN;
        case VK_END:          return MGL_KEY_END;
        case VK_HOME:         return MGL_KEY_HOME;
        case VK_INSERT:       return MGL_KEY_INSERT;
        case VK_DELETE:       return MGL_KEY_DELETE;
        case VK_ADD:          return MGL_KEY_ADD;
        case VK_SUBTRACT:     return MGL_KEY_SUBTRACT;
        case VK_MULTIPLY:     return MGL_KEY_MULTIPLY;
        case VK_DIVIDE:       return MGL_KEY_DIVIDE;
        case VK_LEFT:         return MGL_KEY_LEFT;
        case VK_RIGHT:        return MGL_KEY_RIGHT;
        case VK_UP:           return MGL_KEY_UP;
        case VK_DOWN:         return MGL_KEY_DOWN;
        case VK_PAUSE:        return MGL_KEY_PAUSE;
        case VK_SNAPSHOT:     return MGL_KEY_PRINTSCREEN;
        case VK_VOLUME_DOWN:  return MGL_KEY_AUDIO_LOWER_VOLUME;
        case VK_VOLUME_UP:    return MGL_KEY_AUDIO_RAISE_VOLUME;
        case VK_VOLUME_MUTE:  return MGL_KEY_AUDIO_MUTE;
        case VK_MEDIA_PLAY_PAUSE: return MGL_KEY_AUDIO_PLAY;
        case VK_MEDIA_STOP:   return MGL_KEY_AUDIO_STOP;
        case VK_MEDIA_PREV_TRACK: return MGL_KEY_AUDIO_PREV;
        case VK_MEDIA_NEXT_TRACK: return MGL_KEY_AUDIO_NEXT;
        case VK_CAPITAL:      return MGL_KEY_CAPS_LOCK;
        case VK_SCROLL:       return MGL_KEY_SCROLL_LOCK;
        case VK_SEPARATOR:    return MGL_KEY_NUMPAD_ENTER;
        case VK_OEM_8:        return MGL_KEY_UNKNOWN;
        default:              break;
    }

    /* VK_CONTROL / VK_MENU / VK_SHIFT can arrive for either side. */
    if(vk == VK_CONTROL)
        return extended ? MGL_KEY_RCONTROL : MGL_KEY_LCONTROL;
    if(vk == VK_MENU)
        return extended ? MGL_KEY_RALT : MGL_KEY_LALT;
    if(vk == VK_SHIFT) {
        if(GetKeyState(VK_RSHIFT) & 0x8000)
            return MGL_KEY_RSHIFT;
        return MGL_KEY_LSHIFT;
    }

    return MGL_KEY_UNKNOWN;
}

UINT mgl_key_to_vk(mgl_key key) {
    if(key >= MGL_KEY_A && key <= MGL_KEY_Z)
        return 'A' + (UINT)(key - MGL_KEY_A);
    if(key >= MGL_KEY_NUM0 && key <= MGL_KEY_NUM9)
        return '0' + (UINT)(key - MGL_KEY_NUM0);
    if(key >= MGL_KEY_NUMPAD0 && key <= MGL_KEY_NUMPAD9)
        return VK_NUMPAD0 + (UINT)(key - MGL_KEY_NUMPAD0);
    if(key >= MGL_KEY_F1 && key <= MGL_KEY_F24)
        return VK_F1 + (UINT)(key - MGL_KEY_F1);

    switch(key) {
        case MGL_KEY_ESCAPE:             return VK_ESCAPE;
        case MGL_KEY_LCONTROL:           return VK_LCONTROL;
        case MGL_KEY_LSHIFT:             return VK_LSHIFT;
        case MGL_KEY_LALT:               return VK_LMENU;
        case MGL_KEY_LSYSTEM:            return VK_LWIN;
        case MGL_KEY_RCONTROL:           return VK_RCONTROL;
        case MGL_KEY_RSHIFT:             return VK_RSHIFT;
        case MGL_KEY_RALT:               return VK_RMENU;
        case MGL_KEY_RSYSTEM:            return VK_RWIN;
        case MGL_KEY_MENU:               return VK_APPS;
        case MGL_KEY_LBRACKET:           return VK_OEM_4;
        case MGL_KEY_RBRACKET:           return VK_OEM_6;
        case MGL_KEY_SEMICOLON:          return VK_OEM_1;
        case MGL_KEY_COMMA:              return VK_OEM_COMMA;
        case MGL_KEY_PERIOD:             return VK_OEM_PERIOD;
        case MGL_KEY_QUOTE:              return VK_OEM_7;
        case MGL_KEY_SLASH:              return VK_OEM_2;
        case MGL_KEY_BACKSLASH:          return VK_OEM_5;
        case MGL_KEY_TILDE:              return VK_OEM_3;
        case MGL_KEY_EQUAL:              return VK_OEM_PLUS;
        case MGL_KEY_HYPHEN:             return VK_OEM_MINUS;
        case MGL_KEY_SPACE:              return VK_SPACE;
        case MGL_KEY_ENTER:              return VK_RETURN;
        case MGL_KEY_BACKSPACE:          return VK_BACK;
        case MGL_KEY_TAB:                return VK_TAB;
        case MGL_KEY_PAGEUP:             return VK_PRIOR;
        case MGL_KEY_PAGEDOWN:           return VK_NEXT;
        case MGL_KEY_END:                return VK_END;
        case MGL_KEY_HOME:               return VK_HOME;
        case MGL_KEY_INSERT:             return VK_INSERT;
        case MGL_KEY_DELETE:             return VK_DELETE;
        case MGL_KEY_ADD:                return VK_ADD;
        case MGL_KEY_SUBTRACT:           return VK_SUBTRACT;
        case MGL_KEY_MULTIPLY:           return VK_MULTIPLY;
        case MGL_KEY_DIVIDE:             return VK_DIVIDE;
        case MGL_KEY_LEFT:               return VK_LEFT;
        case MGL_KEY_RIGHT:              return VK_RIGHT;
        case MGL_KEY_UP:                 return VK_UP;
        case MGL_KEY_DOWN:               return VK_DOWN;
        case MGL_KEY_PAUSE:              return VK_PAUSE;
        case MGL_KEY_PRINTSCREEN:        return VK_SNAPSHOT;
        case MGL_KEY_NUMPAD_ENTER:       return VK_RETURN;
        case MGL_KEY_NUMPAD_DIVIDE:      return VK_DIVIDE;
        case MGL_KEY_NUMPAD_MULTIPLY:    return VK_MULTIPLY;
        case MGL_KEY_NUMPAD_SUBTRACT:    return VK_SUBTRACT;
        case MGL_KEY_NUMPAD_ADD:         return VK_ADD;
        case MGL_KEY_NUMPAD_DELETE:      return VK_DECIMAL;
        case MGL_KEY_CAPS_LOCK:          return VK_CAPITAL;
        case MGL_KEY_SCROLL_LOCK:        return VK_SCROLL;
        case MGL_KEY_AUDIO_LOWER_VOLUME: return VK_VOLUME_DOWN;
        case MGL_KEY_AUDIO_RAISE_VOLUME: return VK_VOLUME_UP;
        case MGL_KEY_AUDIO_MUTE:         return VK_VOLUME_MUTE;
        case MGL_KEY_AUDIO_PLAY:         return VK_MEDIA_PLAY_PAUSE;
        case MGL_KEY_AUDIO_STOP:         return VK_MEDIA_STOP;
        case MGL_KEY_AUDIO_PREV:         return VK_MEDIA_PREV_TRACK;
        case MGL_KEY_AUDIO_NEXT:         return VK_MEDIA_NEXT_TRACK;
        default:                         return 0;
    }
}

mgl_mouse_button vk_to_mgl_button(UINT msg) {
    switch(msg) {
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:      return MGL_BUTTON_LEFT;
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:      return MGL_BUTTON_RIGHT;
        case WM_MBUTTONDOWN:
        case WM_MBUTTONUP:      return MGL_BUTTON_MIDDLE;
        default:                return MGL_BUTTON_UNKNOWN;
    }
}

mgl_key_states current_key_states() {
    mgl_key_states states = {};
    states.alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    states.control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    states.shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    states.system = ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) != 0;
    return states;
}

int codepoint_to_utf8(uint32_t codepoint, char out[5]) {
    if(codepoint <= 0x7F) {
        out[0] = (char)codepoint;
        out[1] = '\0';
        return 1;
    } else if(codepoint <= 0x7FF) {
        out[0] = (char)(0xC0 | (codepoint >> 6));
        out[1] = (char)(0x80 | (codepoint & 0x3F));
        out[2] = '\0';
        return 2;
    } else if(codepoint <= 0xFFFF) {
        out[0] = (char)(0xE0 | (codepoint >> 12));
        out[1] = (char)(0x80 | ((codepoint >> 6) & 0x3F));
        out[2] = (char)(0x80 | (codepoint & 0x3F));
        out[3] = '\0';
        return 3;
    } else if(codepoint <= 0x10FFFF) {
        out[0] = (char)(0xF0 | (codepoint >> 18));
        out[1] = (char)(0x80 | ((codepoint >> 12) & 0x3F));
        out[2] = (char)(0x80 | ((codepoint >> 6) & 0x3F));
        out[3] = (char)(0x80 | (codepoint & 0x3F));
        out[4] = '\0';
        return 4;
    }
    out[0] = '\0';
    return 0;
}

void push_event(WindowImpl *impl, const mgl_event &event) {
    impl->events.push_back(event);
}

void update_frame_time_limit_monitor(mgl_window *self) {
    int refresh_rate = 0;
    for(int i = 0; i < self->num_monitors; ++i) {
        const mgl_monitor &monitor = self->monitors[i];
        const bool intersects = self->pos.x < monitor.pos.x + monitor.size.x &&
            self->pos.x + self->size.x > monitor.pos.x &&
            self->pos.y < monitor.pos.y + monitor.size.y &&
            self->pos.y + self->size.y > monitor.pos.y;
        if(intersects && monitor.refresh_rate > refresh_rate)
            refresh_rate = monitor.refresh_rate;
    }
    if(refresh_rate == 0 && self->num_monitors > 0)
        refresh_rate = self->monitors[0].refresh_rate;
    if(refresh_rate == 0)
        refresh_rate = 60;
    self->frame_time_limit_monitor = 1.0 / (double)refresh_rate;
}

void enable_default_gl_state(mgl_context *context) {
    context->gl.glEnable(GL_TEXTURE_2D);
    context->gl.glEnable(GL_BLEND);
    context->gl.glEnable(GL_SCISSOR_TEST);
    if(context->gl.glBlendFuncSeparate)
        context->gl.glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    else
        context->gl.glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    context->gl.glEnableClientState(GL_VERTEX_ARRAY);
    context->gl.glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    context->gl.glEnableClientState(GL_COLOR_ARRAY);
    context->gl.glPixelStorei(GL_PACK_ALIGNMENT, 1);
    context->gl.glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    context->gl.glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    mgl_texture_use(nullptr);
}

bool ensure_share_root_context(mgl_context *context) {
    if(share_root_context && share_root_hdc) {
        if(wglGetCurrentContext() != share_root_context)
            wglMakeCurrent(share_root_hdc, share_root_context);
        return true;
    }

    ensure_window_class_registered();
    if(!window_class_registered)
        return false;

    share_root_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, WINDOW_CLASS_NAME, L"", WS_POPUP,
        0, 0, 1, 1, NULL, NULL, GetModuleHandleW(NULL), NULL);
    if(!share_root_hwnd) {
        fprintf(stderr, "mgl error: failed to create offscreen GL host window (error %lu)\n", (unsigned long)GetLastError());
        return false;
    }

    share_root_hdc = GetDC(share_root_hwnd);
    if(!share_root_hdc) {
        DestroyWindow(share_root_hwnd);
        share_root_hwnd = NULL;
        return false;
    }

    PIXELFORMATDESCRIPTOR pfd = {};
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cRedBits = 8;
    pfd.cGreenBits = 8;
    pfd.cBlueBits = 8;
    pfd.cAlphaBits = 8;
    pfd.cDepthBits = 24;
    pfd.cStencilBits = 8;
    pfd.iLayerType = PFD_MAIN_PLANE;

    const int pf = ChoosePixelFormat(share_root_hdc, &pfd);
    PIXELFORMATDESCRIPTOR chosen = {};
    if(pf == 0 || !DescribePixelFormat(share_root_hdc, pf, sizeof(chosen), &chosen) || !SetPixelFormat(share_root_hdc, pf, &chosen)) {
        fprintf(stderr, "mgl error: failed to set offscreen GL pixel format (error %lu)\n", (unsigned long)GetLastError());
        ReleaseDC(share_root_hwnd, share_root_hdc);
        DestroyWindow(share_root_hwnd);
        share_root_hdc = NULL;
        share_root_hwnd = NULL;
        return false;
    }

    share_root_context = wglCreateContext(share_root_hdc);
    if(!share_root_context || !wglMakeCurrent(share_root_hdc, share_root_context)) {
        fprintf(stderr, "mgl error: failed to create/activate offscreen WGL context (error %lu)\n", (unsigned long)GetLastError());
        if(share_root_context)
            wglDeleteContext(share_root_context);
        ReleaseDC(share_root_hwnd, share_root_hdc);
        DestroyWindow(share_root_hwnd);
        share_root_context = NULL;
        share_root_hdc = NULL;
        share_root_hwnd = NULL;
        return false;
    }

    if(mgl_gl_load_extensions(&context->gl) != 0) {
        fprintf(stderr, "mgl error: failed to load OpenGL extensions on offscreen context\n");
        return false;
    }

    enable_default_gl_state(context);
    return true;
}

void destroy_layered_resources(WindowImpl *impl, mgl_context *context) {
    if(impl->layered_dc) {
        if(impl->layered_old_bmp) {
            SelectObject(impl->layered_dc, impl->layered_old_bmp);
            impl->layered_old_bmp = NULL;
        }
        DeleteDC(impl->layered_dc);
        impl->layered_dc = NULL;
    }
    if(impl->layered_dib) {
        DeleteObject(impl->layered_dib);
        impl->layered_dib = NULL;
    }
    impl->layered_bits = nullptr;

    if(share_root_context && share_root_hdc && wglGetCurrentContext() != share_root_context)
        wglMakeCurrent(share_root_hdc, share_root_context);

    if(impl->fbo) {
        if(context && context->gl.glBindFramebuffer)
            context->gl.glBindFramebuffer(GL_FRAMEBUFFER, 0);
        if(context && context->gl.glDeleteFramebuffers)
            context->gl.glDeleteFramebuffers(1, &impl->fbo);
        impl->fbo = 0;
    }
    if(impl->fbo_color_tex) {
        if(context && context->gl.glDeleteTextures)
            context->gl.glDeleteTextures(1, &impl->fbo_color_tex);
        impl->fbo_color_tex = 0;
    }
    impl->fbo_width = 0;
    impl->fbo_height = 0;
}

bool ensure_layered_surfaces(mgl_window *self, int width, int height) {
    WindowImpl *impl = (WindowImpl*)self->impl;
    if(!impl || !impl->layered || width <= 0 || height <= 0)
        return true;

    mgl_context *context = mgl_get_context();
    if(!ensure_share_root_context(context))
        return false;

    if(impl->fbo && impl->layered_dib && impl->fbo_width == width && impl->fbo_height == height) {
        if(context->gl.glBindFramebuffer)
            context->gl.glBindFramebuffer(GL_FRAMEBUFFER, impl->fbo);
        return true;
    }

    destroy_layered_resources(impl, context);

    HDC screen_dc = GetDC(NULL);
    if(!screen_dc)
        return false;

    impl->layered_dc = CreateCompatibleDC(screen_dc);
    if(impl->layered_dc) {
        BITMAPINFO bmi = {};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = width;
        bmi.bmiHeader.biHeight = height; /* bottom-up DIB matches OpenGL glReadPixels */
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        impl->layered_dib = CreateDIBSection(screen_dc, &bmi, DIB_RGB_COLORS, &impl->layered_bits, NULL, 0);
        if(impl->layered_dib)
            impl->layered_old_bmp = SelectObject(impl->layered_dc, impl->layered_dib);
    }
    ReleaseDC(NULL, screen_dc);

    if(!impl->layered_dc || !impl->layered_dib || !impl->layered_bits) {
        fprintf(stderr, "mgl error: failed to allocate %dx%d layered DIBSection\n", width, height);
        destroy_layered_resources(impl, context);
        return false;
    }

    if(!context->gl.glGenFramebuffers || !context->gl.glBindFramebuffer || !context->gl.glFramebufferTexture2D || !context->gl.glCheckFramebufferStatus) {
        fprintf(stderr, "mgl error: OpenGL FBO functions are not available for transparent overlay\n");
        destroy_layered_resources(impl, context);
        return false;
    }

    const mgl_texture *prev_tex = mgl_texture_current_texture();
    context->gl.glGenTextures(1, &impl->fbo_color_tex);
    context->gl.glBindTexture(GL_TEXTURE_2D, impl->fbo_color_tex);
    context->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    context->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    context->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    context->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    context->gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    mgl_texture_use(prev_tex);

    context->gl.glGenFramebuffers(1, &impl->fbo);
    context->gl.glBindFramebuffer(GL_FRAMEBUFFER, impl->fbo);
    context->gl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, impl->fbo_color_tex, 0);

    const unsigned int status = context->gl.glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if(status != GL_FRAMEBUFFER_COMPLETE) {
        fprintf(stderr, "mgl error: FBO incomplete (0x%x) for %dx%d\n", status, width, height);
        destroy_layered_resources(impl, context);
        return false;
    }

    impl->fbo_width = width;
    impl->fbo_height = height;
    return true;
}

void dump_layered_bmp(const char *path, int width, int height, const void *bgra_bottom_up) {
    if(!path || !*path || width <= 0 || height <= 0 || !bgra_bottom_up)
        return;

    FILE *f = fopen(path, "wb");
    if(!f)
        return;

    const uint32_t image_size = (uint32_t)width * (uint32_t)height * 4u;
    const uint32_t offset = 14u + 40u;
    const uint32_t file_size = offset + image_size;

    uint8_t header[54] = {};
    header[0] = 'B';
    header[1] = 'M';
    memcpy(header + 2, &file_size, 4);
    memcpy(header + 10, &offset, 4);

    BITMAPINFOHEADER bih = {};
    bih.biSize = sizeof(bih);
    bih.biWidth = width;
    bih.biHeight = height; /* positive = bottom-up */
    bih.biPlanes = 1;
    bih.biBitCount = 32;
    bih.biCompression = BI_RGB;
    bih.biSizeImage = image_size;
    memcpy(header + 14, &bih, sizeof(bih));

    fwrite(header, 1, sizeof(header), f);
    fwrite(bgra_bottom_up, 1, image_size, f);
    fclose(f);
}

void on_resize(mgl_window *self, int width, int height) {
    self->size.x = width;
    self->size.y = height;

    WindowImpl *impl = (WindowImpl*)self->impl;
    if(impl && impl->gl_ready) {
        if(impl->layered && width > 0 && height > 0)
            ensure_layered_surfaces(self, width, height);

        mgl_view view = {};
        view.position = mgl_vec2i{0, 0};
        view.size = self->size;
        mgl_window_set_view(self, &view);

        mgl_scissor scissor = {};
        scissor.position = mgl_vec2i{0, 0};
        scissor.size = self->size;
        mgl_window_set_scissor(self, &scissor);
    }

    update_frame_time_limit_monitor(self);
}

void on_move(mgl_window *self, int x, int y) {
    self->pos.x = x;
    self->pos.y = y;
    update_frame_time_limit_monitor(self);
}

void load_monitors(mgl_window *self) {
    WindowImpl *impl = (WindowImpl*)self->impl;
    impl->monitor_names.clear();
    self->num_monitors = 0;

    struct MonitorEnumData {
        mgl_window *self;
        WindowImpl *impl;
    } data = { self, impl };

    EnumDisplayMonitors(NULL, NULL, [](HMONITOR monitor, HDC, LPRECT, LPARAM lparam) -> BOOL {
        MonitorEnumData *d = (MonitorEnumData*)lparam;
        MONITORINFOEXW info = {};
        info.cbSize = sizeof(info);
        if(!GetMonitorInfoW(monitor, &info))
            return TRUE;
        if(d->self->num_monitors >= MGL_MAX_MONITORS)
            return FALSE;

        int refresh_rate = 0;
        DEVMODEW devmode = {};
        devmode.dmSize = sizeof(devmode);
        if(EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &devmode))
            refresh_rate = (int)devmode.dmDisplayFrequency;
        if(refresh_rate <= 1)
            refresh_rate = 60;

        const int index = d->self->num_monitors;
        d->impl->monitor_names.push_back(mglwin::wide_to_utf8(info.szDevice));

        mgl_monitor &out = d->self->monitors[index];
        out.id = index + 1;
        out.crtc_id = index + 1;
        out.name = NULL;
        out.pos.x = info.rcMonitor.left;
        out.pos.y = info.rcMonitor.top;
        out.size.x = info.rcMonitor.right - info.rcMonitor.left;
        out.size.y = info.rcMonitor.bottom - info.rcMonitor.top;
        out.refresh_rate = refresh_rate;
        ++d->self->num_monitors;
        return TRUE;
    }, (LPARAM)&data);

    for(int i = 0; i < self->num_monitors; ++i)
        self->monitors[i].name = impl->monitor_names[(size_t)i].c_str();

    update_frame_time_limit_monitor(self);
}

RECT monitor_rect_for_point(POINT point) {
    HMONITOR monitor = MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    if(monitor && GetMonitorInfoW(monitor, &info))
        return info.rcMonitor;

    RECT rect = {};
    rect.right = GetSystemMetrics(SM_CXSCREEN);
    rect.bottom = GetSystemMetrics(SM_CYSCREEN);
    return rect;
}

void clamp_client_size(mgl_window *self, int &width, int &height) {
    WindowImpl *impl = (WindowImpl*)self->impl;
    width = std::max(width, 0);
    height = std::max(height, 0);
    if(impl->min_size.x > 0 && width < impl->min_size.x)
        width = impl->min_size.x;
    if(impl->min_size.y > 0 && height < impl->min_size.y)
        height = impl->min_size.y;
    if(impl->max_size.x > 0 && width > impl->max_size.x)
        width = impl->max_size.x;
    if(impl->max_size.y > 0 && height > impl->max_size.y)
        height = impl->max_size.y;
}

void destroy_zombies(bool include_root) {
    std::vector<ZombieWindow> remaining;
    remaining.reserve(zombies.size());

    for(const ZombieWindow &zombie : zombies) {
        if(zombie.is_root && !include_root) {
            remaining.push_back(zombie);
            continue;
        }

        if(zombie.hglrc) {
            wglMakeCurrent(NULL, NULL);
            wglDeleteContext(zombie.hglrc);
        }
        if(zombie.hdc && zombie.hwnd)
            ReleaseDC(zombie.hwnd, zombie.hdc);
        if(zombie.hwnd && IsWindow(zombie.hwnd))
            DestroyWindow(zombie.hwnd);

        if(zombie.hglrc == share_root_context) {
            share_root_context = NULL;
            share_root_hdc = NULL;
            share_root_hwnd = NULL;
        }
    }

    zombies.swap(remaining);
}

void show_window(mgl_window *self) {
    WindowImpl *impl = (WindowImpl*)self->impl;
    if(!impl->hwnd)
        return;

    const bool no_activate = (impl->window_type == MGL_WINDOW_TYPE_NOTIFICATION);
    if(no_activate) {
        ShowWindow(impl->hwnd, SW_SHOWNOACTIVATE);
        SetWindowPos(impl->hwnd, HWND_TOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        return;
    }

    ShowWindow(impl->hwnd, SW_SHOW);
    SetWindowPos(impl->hwnd, impl->topmost ? HWND_TOPMOST : HWND_TOP, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);

    /* Borderless overlays often have to fight the foreground lock. Attaching to
       the current foreground thread makes SetForegroundWindow reliable. */
    HWND foreground = GetForegroundWindow();
    const DWORD foreground_thread = foreground ? GetWindowThreadProcessId(foreground, NULL) : 0;
    const DWORD current_thread = GetCurrentThreadId();
    const bool attached = foreground_thread != 0 && foreground_thread != current_thread &&
        AttachThreadInput(current_thread, foreground_thread, TRUE);
    SetForegroundWindow(impl->hwnd);
    SetActiveWindow(impl->hwnd);
    SetFocus(impl->hwnd);
    if(attached)
        AttachThreadInput(current_thread, foreground_thread, FALSE);
}

void hide_window(mgl_window *self) {
    WindowImpl *impl = (WindowImpl*)self->impl;
    ReleaseCapture();
    if(impl->hwnd && IsWindow(impl->hwnd)) {
        ShowWindow(impl->hwnd, SW_HIDE);
        SetWindowPos(impl->hwnd, NULL, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_HIDEWINDOW);
    }
}

void set_fullscreen_geometry(mgl_window *self, bool fullscreen) {
    WindowImpl *impl = (WindowImpl*)self->impl;
    if(impl->fullscreen == fullscreen)
        return;

    if(fullscreen) {
        GetWindowRect(impl->hwnd, &impl->windowed_rect);
        POINT center = {
            self->pos.x + self->size.x / 2,
            self->pos.y + self->size.y / 2
        };
        if(self->size.x <= 0 || self->size.y <= 0) {
            center.x = self->pos.x;
            center.y = self->pos.y;
        }
        RECT monitor = monitor_rect_for_point(center);
        impl->fullscreen = true;

        on_move(self, monitor.left, monitor.top);
        on_resize(self, monitor.right - monitor.left, monitor.bottom - monitor.top);
        const UINT swp_flags = SWP_NOACTIVATE | (impl->layered ? 0u : SWP_FRAMECHANGED) | (impl->topmost ? 0u : SWP_NOZORDER);
        SetWindowPos(impl->hwnd, impl->topmost ? HWND_TOPMOST : HWND_TOP,
            monitor.left, monitor.top,
            monitor.right - monitor.left, monitor.bottom - monitor.top,
            swp_flags);
    } else {
        impl->fullscreen = false;
        const int width = impl->windowed_rect.right - impl->windowed_rect.left;
        const int height = impl->windowed_rect.bottom - impl->windowed_rect.top;
        on_move(self, impl->windowed_rect.left, impl->windowed_rect.top);
        on_resize(self, width, height);
        const UINT swp_flags = SWP_NOACTIVATE | (impl->layered ? 0u : SWP_FRAMECHANGED) | (impl->topmost ? 0u : SWP_NOZORDER);
        SetWindowPos(impl->hwnd, impl->topmost ? HWND_TOPMOST : HWND_TOP,
            impl->windowed_rect.left, impl->windowed_rect.top, width, height,
            swp_flags);
    }
}

bool create_gl_context(mgl_window *self) {
    WindowImpl *impl = (WindowImpl*)self->impl;
    mgl_context *context = mgl_get_context();

    impl->hdc = GetDC(impl->hwnd);
    if(!impl->hdc) {
        fprintf(stderr, "mgl error: GetDC failed\n");
        return false;
    }

    PIXELFORMATDESCRIPTOR pfd = {};
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cRedBits = 8;
    pfd.cGreenBits = 8;
    pfd.cBlueBits = 8;
    pfd.cAlphaBits = impl->support_alpha ? 8 : 0;
    pfd.cDepthBits = 24;
    pfd.cStencilBits = 8;
    pfd.iLayerType = PFD_MAIN_PLANE;

    if(impl->support_alpha)
        pfd.dwFlags |= PFD_SUPPORT_COMPOSITION;

    int pixel_format = ChoosePixelFormat(impl->hdc, &pfd);
    if(pixel_format == 0 && impl->support_alpha) {
        /* Some drivers refuse PFD_SUPPORT_COMPOSITION / alpha. Retry with a
           plain format so the overlay still renders (opaque desktop backdrop). */
        pfd.dwFlags &= ~PFD_SUPPORT_COMPOSITION;
        pfd.cAlphaBits = 8;
        pixel_format = ChoosePixelFormat(impl->hdc, &pfd);
    }
    if(pixel_format == 0) {
        pfd.cAlphaBits = 0;
        pfd.dwFlags &= ~PFD_SUPPORT_COMPOSITION;
        pixel_format = ChoosePixelFormat(impl->hdc, &pfd);
    }
    if(pixel_format == 0) {
        fprintf(stderr, "mgl error: ChoosePixelFormat failed (error %lu)\n", (unsigned long)GetLastError());
        return false;
    }

    PIXELFORMATDESCRIPTOR chosen = {};
    DescribePixelFormat(impl->hdc, pixel_format, sizeof(chosen), &chosen);
    if(!SetPixelFormat(impl->hdc, pixel_format, &chosen)) {
        fprintf(stderr, "mgl error: SetPixelFormat failed (error %lu)\n", (unsigned long)GetLastError());
        return false;
    }

    wglMakeCurrent(NULL, NULL);
    impl->hglrc = wglCreateContext(impl->hdc);
    if(!impl->hglrc) {
        fprintf(stderr, "mgl error: wglCreateContext failed (error %lu)\n", (unsigned long)GetLastError());
        return false;
    }

    if(share_root_context && share_root_context != impl->hglrc) {
        if(!wglShareLists(share_root_context, impl->hglrc))
            fprintf(stderr, "mgl warning: wglShareLists failed (error %lu)\n", (unsigned long)GetLastError());
    }

    if(!wglMakeCurrent(impl->hdc, impl->hglrc)) {
        fprintf(stderr, "mgl error: wglMakeCurrent failed (error %lu)\n", (unsigned long)GetLastError());
        wglDeleteContext(impl->hglrc);
        impl->hglrc = NULL;
        return false;
    }

    if(mgl_gl_load_extensions(&context->gl) != 0) {
        fprintf(stderr, "mgl error: failed to load required OpenGL functions\n");
        return false;
    }

    impl->gl_ready = true;
    impl->owns_gl_context = true;
    if(!share_root_context) {
        share_root_context = impl->hglrc;
        share_root_hdc = impl->hdc;
        share_root_hwnd = impl->hwnd;
    }

    impl->swap_interval = (PFN_wglSwapIntervalEXT)wglGetProcAddress("wglSwapIntervalEXT");

    enable_default_gl_state(context);

    if(impl->swap_interval)
        impl->swap_interval(1);

    return true;
}

LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    if(msg == WM_NCCREATE) {
        CREATESTRUCTW *create = (CREATESTRUCTW*)lparam;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)create->lpCreateParams);
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }

    mgl_window *self = (mgl_window*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if(!self) {
        if(msg == WM_NCCREATE)
            return TRUE;
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }

    WindowImpl *impl = (WindowImpl*)self->impl;
    if(!impl)
        return DefWindowProcW(hwnd, msg, wparam, lparam);

    switch(msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            ValidateRect(hwnd, NULL);
            return 0;
        }

        case WM_GETMINMAXINFO: {
            MINMAXINFO *info = (MINMAXINFO*)lparam;
            if(impl->min_size.x > 0)
                info->ptMinTrackSize.x = impl->min_size.x;
            if(impl->min_size.y > 0)
                info->ptMinTrackSize.y = impl->min_size.y;
            if(impl->max_size.x > 0)
                info->ptMaxTrackSize.x = impl->max_size.x;
            if(impl->max_size.y > 0)
                info->ptMaxTrackSize.y = impl->max_size.y;
            return 0;
        }

        case WM_SIZE: {
            if(wparam == SIZE_MINIMIZED)
                return 0;
            const int width = (int)LOWORD(lparam);
            const int height = (int)HIWORD(lparam);
            if(width == self->size.x && height == self->size.y)
                return 0;
            on_resize(self, width, height);

            mgl_event event = {};
            event.type = MGL_EVENT_RESIZED;
            event.size.width = width;
            event.size.height = height;
            push_event(impl, event);
            return 0;
        }

        case WM_MOVE: {
            RECT rect = {};
            if(GetWindowRect(hwnd, &rect))
                on_move(self, rect.left, rect.top);
            return 0;
        }

        case WM_SETFOCUS: {
            self->focused = true;
            mgl_event event = {};
            event.type = MGL_EVENT_GAINED_FOCUS;
            push_event(impl, event);
            return 0;
        }

        case WM_KILLFOCUS: {
            self->focused = false;
            mgl_event event = {};
            event.type = MGL_EVENT_LOST_FOCUS;
            push_event(impl, event);
            return 0;
        }

        case WM_CLOSE: {
            mgl_event event = {};
            event.type = MGL_EVENT_CLOSED;
            push_event(impl, event);
            self->open = false;
            return 0;
        }

        case WM_DESTROY: {
            self->open = false;
            return 0;
        }

        case WM_MOUSEMOVE: {
            const int x = GET_X_LPARAM(lparam);
            const int y = GET_Y_LPARAM(lparam);
            self->cursor_position.x = x;
            self->cursor_position.y = y;

            if(!impl->tracking_mouse_leave) {
                TRACKMOUSEEVENT track = {};
                track.cbSize = sizeof(track);
                track.dwFlags = TME_LEAVE;
                track.hwndTrack = hwnd;
                if(TrackMouseEvent(&track))
                    impl->tracking_mouse_leave = true;
            }

            mgl_event event = {};
            event.type = MGL_EVENT_MOUSE_MOVED;
            event.mouse_move.x = x;
            event.mouse_move.y = y;
            event.mouse_move.key_states = current_key_states();
            push_event(impl, event);
            return 0;
        }

        case WM_MOUSELEAVE: {
            impl->tracking_mouse_leave = false;
            return 0;
        }

        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN:
        case WM_XBUTTONDOWN: {
            SetCapture(hwnd);
            self->cursor_position.x = GET_X_LPARAM(lparam);
            self->cursor_position.y = GET_Y_LPARAM(lparam);

            mgl_event event = {};
            event.type = MGL_EVENT_MOUSE_BUTTON_PRESSED;
            if(msg == WM_XBUTTONDOWN)
                event.mouse_button.button = (GET_XBUTTON_WPARAM(wparam) == XBUTTON1) ? MGL_BUTTON_XBUTTON1 : MGL_BUTTON_XBUTTON2;
            else
                event.mouse_button.button = vk_to_mgl_button(msg);
            event.mouse_button.x = self->cursor_position.x;
            event.mouse_button.y = self->cursor_position.y;
            event.mouse_button.key_states = current_key_states();
            push_event(impl, event);
            return 0;
        }

        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
        case WM_MBUTTONUP:
        case WM_XBUTTONUP: {
            ReleaseCapture();
            self->cursor_position.x = GET_X_LPARAM(lparam);
            self->cursor_position.y = GET_Y_LPARAM(lparam);

            mgl_event event = {};
            event.type = MGL_EVENT_MOUSE_BUTTON_RELEASED;
            if(msg == WM_XBUTTONUP)
                event.mouse_button.button = (GET_XBUTTON_WPARAM(wparam) == XBUTTON1) ? MGL_BUTTON_XBUTTON1 : MGL_BUTTON_XBUTTON2;
            else
                event.mouse_button.button = vk_to_mgl_button(msg);
            event.mouse_button.x = self->cursor_position.x;
            event.mouse_button.y = self->cursor_position.y;
            event.mouse_button.key_states = current_key_states();
            push_event(impl, event);
            return 0;
        }

        case WM_MOUSEWHEEL: {
            POINT point = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
            ScreenToClient(hwnd, &point);
            self->cursor_position.x = point.x;
            self->cursor_position.y = point.y;

            const int raw_delta = GET_WHEEL_DELTA_WPARAM(wparam);
            impl->wheel_remainder += (double)raw_delta;
            int steps = 0;
            while(impl->wheel_remainder >= (double)WHEEL_DELTA) {
                impl->wheel_remainder -= (double)WHEEL_DELTA;
                ++steps;
            }
            while(impl->wheel_remainder <= -(double)WHEEL_DELTA) {
                impl->wheel_remainder += (double)WHEEL_DELTA;
                --steps;
            }
            if(steps == 0 && raw_delta != 0)
                steps = raw_delta > 0 ? 1 : -1;

            mgl_event event = {};
            event.type = MGL_EVENT_MOUSE_WHEEL_SCROLLED;
            event.mouse_wheel_scroll.delta = steps;
            event.mouse_wheel_scroll.x = point.x;
            event.mouse_wheel_scroll.y = point.y;
            event.mouse_wheel_scroll.key_states = current_key_states();
            push_event(impl, event);
            return 0;
        }

        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            if(!self->key_repeat_enabled && wparam == impl->prev_keycode && !impl->key_was_released) {
                return 0;
            }
            impl->prev_keycode = wparam;
            impl->key_was_released = false;

            mgl_event event = {};
            event.type = MGL_EVENT_KEY_PRESSED;
            event.key.code = (int)vk_to_mgl_key((UINT)wparam, lparam);
            event.key.key_states = current_key_states();
            push_event(impl, event);
            return 0;
        }

        case WM_KEYUP:
        case WM_SYSKEYUP: {
            if(wparam == impl->prev_keycode)
                impl->key_was_released = true;

            mgl_event event = {};
            event.type = MGL_EVENT_KEY_RELEASED;
            event.key.code = (int)vk_to_mgl_key((UINT)wparam, lparam);
            event.key.key_states = current_key_states();
            push_event(impl, event);
            return 0;
        }

        case WM_CHAR:
        case WM_SYSCHAR: {
            uint32_t codepoint = 0;
            const wchar_t ch = (wchar_t)wparam;
            if(ch >= 0xD800 && ch <= 0xDBFF) {
                impl->pending_high_surrogate = ch;
                return 0;
            } else if(ch >= 0xDC00 && ch <= 0xDFFF) {
                if(impl->pending_high_surrogate) {
                    codepoint = 0x10000u +
                        (((uint32_t)impl->pending_high_surrogate - 0xD800u) << 10) +
                        ((uint32_t)ch - 0xDC00u);
                    impl->pending_high_surrogate = 0;
                } else {
                    return 0;
                }
            } else {
                codepoint = (uint32_t)ch;
            }

            char utf8[5] = {};
            const int utf8_len = codepoint_to_utf8(codepoint, utf8);
            if(utf8_len <= 0)
                return 0;

            mgl_event event = {};
            event.type = MGL_EVENT_TEXT_ENTERED;
            event.text.codepoint = codepoint;
            event.text.size = utf8_len;
            memcpy(event.text.str, utf8, (size_t)utf8_len + 1);
            push_event(impl, event);
            return 0;
        }

        case WM_SETCURSOR: {
            if(!impl->cursor_visible) {
                SetCursor(NULL);
                return TRUE;
            }
            return DefWindowProcW(hwnd, msg, wparam, lparam);
        }

        default:
            break;
    }

    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

bool create_window_internal(mgl_window *self, const char *title, const mgl_window_create_params *params, HWND existing_window) {
    WindowImpl *impl = (WindowImpl*)self->impl;
    mgl_context *context = mgl_get_context();

    /* Make sure the UI thread uses physical pixels even if the process-level
       DPI awareness was already fixed by another subsystem. */
    {
        typedef BOOL (WINAPI *PFN_SetThreadDpiAwarenessContext)(DPI_AWARENESS_CONTEXT);
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        PFN_SetThreadDpiAwarenessContext set_thread_context = user32
            ? (PFN_SetThreadDpiAwarenessContext)GetProcAddress(user32, "SetThreadDpiAwarenessContext")
            : nullptr;
        if(set_thread_context)
            set_thread_context(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    }

    mgl_window_create_params defaults = {};
    defaults.position = mgl_vec2i{0, 0};
    defaults.size = mgl_vec2i{1280, 720};
    defaults.background_color = mgl_color{0, 0, 0, 255};
    defaults.window_type = MGL_WINDOW_TYPE_NORMAL;
    defaults.graphics_api = MGL_GRAPHICS_API_EGL;
    if(!params)
        params = &defaults;

    impl->support_alpha = params->support_alpha;
    impl->window_type = params->window_type;
    impl->layered = params->support_alpha && !existing_window;
    impl->topmost = params->window_type == MGL_WINDOW_TYPE_DIALOG ||
        params->window_type == MGL_WINDOW_TYPE_NOTIFICATION ||
        params->window_type == MGL_WINDOW_TYPE_OVERLAY;
    impl->min_size = params->min_size;
    impl->max_size = params->max_size;
    impl->fullscreen = false;

    mgl_vec2i initial_pos = params->position;
    mgl_vec2i initial_size = params->size;
    if(initial_size.x <= 0 || initial_size.y <= 0) {
        POINT point = { initial_pos.x, initial_pos.y };
        RECT monitor = monitor_rect_for_point(point);
        if(initial_pos.x == 0 && initial_pos.y == 0) {
            initial_pos.x = monitor.left;
            initial_pos.y = monitor.top;
        }
        initial_size.x = monitor.right - monitor.left;
        initial_size.y = monitor.bottom - monitor.top;
    }

    impl->windowed_rect.left = initial_pos.x;
    impl->windowed_rect.top = initial_pos.y;
    impl->windowed_rect.right = initial_pos.x + initial_size.x;
    impl->windowed_rect.bottom = initial_pos.y + initial_size.y;

    if(existing_window) {
        impl->hwnd = existing_window;
        RECT client = {};
        GetClientRect(existing_window, &client);
        on_resize(self, client.right - client.left, client.bottom - client.top);
        on_move(self, initial_pos.x, initial_pos.y);
    } else {
        ensure_window_class_registered();
        if(!window_class_registered) {
            fprintf(stderr, "mgl error: failed to register Win32 window class (error %lu)\n", (unsigned long)GetLastError());
            return false;
        }

        const bool popup = params->support_alpha || params->override_redirect || params->hide_decorations ||
            params->window_type == MGL_WINDOW_TYPE_OVERLAY ||
            params->window_type == MGL_WINDOW_TYPE_NOTIFICATION;
        DWORD style = popup ? WS_POPUP : WS_OVERLAPPEDWINDOW;
        DWORD ex_style = WS_EX_TOOLWINDOW;
        if(impl->topmost)
            ex_style |= WS_EX_TOPMOST;
        if(impl->layered)
            ex_style |= WS_EX_LAYERED;
        if(params->window_type == MGL_WINDOW_TYPE_NOTIFICATION)
            ex_style |= WS_EX_NOACTIVATE | WS_EX_TRANSPARENT;

        const std::wstring wide_title = mglwin::utf8_to_wide(title ? title : "");
        impl->title = wide_title;

        impl->hwnd = CreateWindowExW(ex_style, WINDOW_CLASS_NAME, wide_title.c_str(), style,
            initial_pos.x, initial_pos.y, initial_size.x, initial_size.y,
            (HWND)params->parent_window, NULL, GetModuleHandleW(NULL), self);
        if(!impl->hwnd) {
            fprintf(stderr, "mgl error: CreateWindowExW failed (error %lu)\n", (unsigned long)GetLastError());
            return false;
        }

        if(params->hide_decorations || popup)
            SetWindowLongPtrW(impl->hwnd, GWL_STYLE, WS_POPUP);

        (void)params->class_name;
    }

    if(!impl->hwnd)
        return false;

    if(params->hidden) {
        ShowWindow(impl->hwnd, SW_HIDE);
    }

    RECT client = {};
    GetClientRect(impl->hwnd, &client);

    if(impl->layered) {
        /* Keep OpenGL rendering offscreen in an FBO and present via UpdateLayeredWindow
           so NVIDIA/AMD drivers never enter fullscreen-exclusive flip mode or break DWM alpha. */
        if(!ensure_share_root_context(context))
            return false;
        impl->hdc = share_root_hdc;
        impl->hglrc = share_root_context;
        impl->owns_gl_context = false;
        impl->gl_ready = true;
    } else {
        on_resize(self, client.right - client.left, client.bottom - client.top);
        if(!create_gl_context(self)) {
            return false;
        }
    }

    load_monitors(self);

    context->current_window = self;
    self->vsync_enabled = true;
    self->key_repeat_enabled = true;
    self->low_latency = false;
    self->open = true;
    self->focused = false;
    mgl_clock_init(&self->frame_timer);

    on_move(self, initial_pos.x, initial_pos.y);
    on_resize(self, client.right - client.left, client.bottom - client.top);

    mgl_window_clear(self, params->background_color);
    if(self->swap_buffers)
        self->swap_buffers(self);

    if(!params->hidden) {
        show_window(self);
    }

    return true;
}

void destroy_window(mgl_window *self) {
    WindowImpl *impl = (WindowImpl*)self->impl;
    if(!impl)
        return;

    hide_window(self);

    mgl_context *context = mgl_get_context();
    if(impl->layered)
        destroy_layered_resources(impl, context);

    if(impl->owns_gl_context && impl->hglrc) {
        if(impl->hglrc == share_root_context) {
            /* Keep the root context alive so textures can be deleted correctly
               when the next window is created (shared context group). */
            bool already_registered = false;
            for(const ZombieWindow &existing : zombies) {
                if(existing.hglrc == impl->hglrc) {
                    already_registered = true;
                    break;
                }
            }
            if(!already_registered) {
                ZombieWindow zombie;
                zombie.hwnd = impl->hwnd;
                zombie.hdc = impl->hdc;
                zombie.hglrc = impl->hglrc;
                zombie.is_root = true;
                zombies.push_back(zombie);
            }
        } else {
            wglMakeCurrent(NULL, NULL);
            wglDeleteContext(impl->hglrc);
            if(impl->hdc && impl->hwnd)
                ReleaseDC(impl->hwnd, impl->hdc);
            if(impl->hwnd && IsWindow(impl->hwnd))
                DestroyWindow(impl->hwnd);

            /* Keep a valid (shared) context current so texture destructors that
               run after the window is gone still delete the right objects. */
            if(share_root_context && share_root_hdc)
                wglMakeCurrent(share_root_hdc, share_root_context);
        }
    } else {
        if(!impl->layered && impl->hdc && impl->hwnd)
            ReleaseDC(impl->hwnd, impl->hdc);
        if(impl->hwnd && IsWindow(impl->hwnd))
            DestroyWindow(impl->hwnd);
        if(share_root_context && share_root_hdc)
            wglMakeCurrent(share_root_hdc, share_root_context);
    }

    if(context->current_window == self)
        context->current_window = NULL;

    delete impl;
    self->impl = NULL;
    self->open = false;
}

} // namespace

namespace mglwin {
void win32_shutdown() {
    destroy_zombies(true);
    if(share_root_context) {
        wglMakeCurrent(NULL, NULL);
        wglDeleteContext(share_root_context);
        share_root_context = NULL;
    }
    if(share_root_hdc && share_root_hwnd) {
        ReleaseDC(share_root_hwnd, share_root_hdc);
        share_root_hdc = NULL;
    }
    if(share_root_hwnd && IsWindow(share_root_hwnd)) {
        DestroyWindow(share_root_hwnd);
        share_root_hwnd = NULL;
    }
}
}

extern "C" {

void mgl_window_win32_install_vtable(mgl_window *self);

int mgl_window_create(mgl_window *self, const char *title, const mgl_window_create_params *params) {
    memset(self, 0, sizeof(*self));
    self->vsync_enabled = true;
    self->key_repeat_enabled = true;
    mgl_clock_init(&self->frame_timer);

    WindowImpl *impl = new (std::nothrow) WindowImpl();
    if(!impl)
        return -1;
    self->impl = impl;

    self->get_system_handle = NULL;
    self->deinit = NULL;
    self->close = NULL;
    self->poll_event = NULL;
    self->inject_x11_event = NULL;
    self->swap_buffers = NULL;
    self->set_visible = NULL;

    mgl_window_win32_install_vtable(self);

    if(!create_window_internal(self, title, params, NULL)) {
        destroy_window(self);
        return -1;
    }
    return 0;
}

int mgl_window_init_from_existing_window(mgl_window *self, mgl_window_handle existing_window) {
    memset(self, 0, sizeof(*self));
    self->vsync_enabled = true;
    self->key_repeat_enabled = true;
    mgl_clock_init(&self->frame_timer);

    WindowImpl *impl = new (std::nothrow) WindowImpl();
    if(!impl)
        return -1;
    self->impl = impl;

    mgl_window_win32_install_vtable(self);

    mgl_window_create_params params = {};
    params.size = mgl_vec2i{0, 0};
    params.background_color = mgl_color{0, 0, 0, 255};
    params.window_type = MGL_WINDOW_TYPE_NORMAL;
    if(!create_window_internal(self, "", &params, (HWND)existing_window)) {
        destroy_window(self);
        return -1;
    }
    return 0;
}

void mgl_window_deinit(mgl_window *self) {
    if(!self->impl)
        return;
    destroy_window(self);
}

void mgl_window_clear(mgl_window *self, mgl_color color) {
    WindowImpl *impl = self ? (WindowImpl*)self->impl : NULL;
    mgl_context *context = mgl_get_context();
    if(!context->gl.glClearColor)
        return;

    if(impl && impl->layered) {
        if(share_root_context && share_root_hdc && wglGetCurrentContext() != share_root_context)
            wglMakeCurrent(share_root_hdc, share_root_context);
        if(context->gl.glBindFramebuffer && impl->fbo)
            context->gl.glBindFramebuffer(GL_FRAMEBUFFER, impl->fbo);
    } else if(impl && context->gl.glBindFramebuffer) {
        context->gl.glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }

    if(context->gl.glDisable)
        context->gl.glDisable(GL_SCISSOR_TEST);
    if(impl && impl->layered) {
        const float a = (float)color.a / 255.0f;
        context->gl.glClearColor(
            ((float)color.r / 255.0f) * a,
            ((float)color.g / 255.0f) * a,
            ((float)color.b / 255.0f) * a,
            a);
    } else {
        context->gl.glClearColor((float)color.r / 255.0f, (float)color.g / 255.0f, (float)color.b / 255.0f, (float)color.a / 255.0f);
    }
    context->gl.glClear(GL_COLOR_BUFFER_BIT);
    if(context->gl.glEnable)
        context->gl.glEnable(GL_SCISSOR_TEST);
}

bool mgl_window_poll_event(mgl_window *self, mgl_event *event) {
    WindowImpl *impl = (WindowImpl*)self->impl;
    if(!impl)
        return false;

    while(impl->events.empty()) {
        MSG msg;
        /* Pump only this window (and thread-level WM_QUIT) so WM_HOTKEY messages
           for GlobalHotkeysWin's hidden message window stay intact for poll_events(). */
        if(!PeekMessageW(&msg, NULL, WM_QUIT, WM_QUIT, PM_REMOVE) &&
           (!impl->hwnd || !PeekMessageW(&msg, impl->hwnd, 0, 0, PM_REMOVE))) {
            return false;
        }

        if(msg.message == WM_QUIT) {
            impl->exit_requested = true;
            self->open = false;
            mgl_event closed = {};
            closed.type = MGL_EVENT_CLOSED;
            push_event(impl, closed);
            break;
        }

        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if(impl->events.empty())
        return false;

    *event = impl->events.front();
    impl->events.pop_front();
    return true;
}

bool mgl_window_inject_x11_event(mgl_window *self, XEvent *xev, mgl_event *event) {
    (void)self;
    (void)xev;
    (void)event;
    return false;
}

void mgl_window_display(mgl_window *self) {
    mgl_context *context = mgl_get_context();
    WindowImpl *impl = (WindowImpl*)self->impl;
    if(!self->swap_buffers || !impl || !impl->hdc)
        return;

    self->swap_buffers(self);
    if(self->low_latency && context->gl.glFlush && context->gl.glFinish) {
        context->gl.glFlush();
        context->gl.glFinish();
    }

    if(self->frame_time_limit > 0.000001) {
        const double time_left = self->frame_time_limit - mgl_clock_get_elapsed_time_seconds(&self->frame_timer);
        if(time_left > 0.000001)
            mglwin::sleep_seconds(time_left);
        mgl_clock_restart(&self->frame_timer);
    } else if(self->vsync_enabled && self->frame_time_limit_monitor > 0.000001) {
        const double time_left = self->frame_time_limit_monitor - mgl_clock_get_elapsed_time_seconds(&self->frame_timer);
        if(time_left > 0.000001)
            mglwin::sleep_seconds(time_left);
        mgl_clock_restart(&self->frame_timer);
    }
}

void mgl_window_set_view(mgl_window *self, mgl_view *new_view) {
    mgl_context *context = mgl_get_context();
    self->view = *new_view;
    if(context->gl.glViewport)
        context->gl.glViewport(new_view->position.x, self->size.y - new_view->size.y - new_view->position.y, new_view->size.x, new_view->size.y);
    if(context->gl.glMatrixMode) {
        context->gl.glMatrixMode(GL_PROJECTION);
        context->gl.glLoadIdentity();
        context->gl.glOrtho(0.0, new_view->size.x, new_view->size.y, 0.0, 0.0, 1.0);
        context->gl.glMatrixMode(GL_MODELVIEW);
        context->gl.glLoadIdentity();
    }
}

void mgl_window_get_view(mgl_window *self, mgl_view *view) {
    *view = self->view;
}

void mgl_window_set_scissor(mgl_window *self, const mgl_scissor *new_scissor) {
    mgl_context *context = mgl_get_context();
    self->scissor = *new_scissor;
    if(context->gl.glScissor)
        context->gl.glScissor(self->scissor.position.x, self->size.y - self->scissor.position.y - self->scissor.size.y, self->scissor.size.x, self->scissor.size.y);
}

void mgl_window_get_scissor(mgl_window *self, mgl_scissor *scissor) {
    *scissor = self->scissor;
}

void mgl_window_set_visible(mgl_window *self, bool visible) {
    if(!self->impl)
        return;
    if(visible)
        show_window(self);
    else
        hide_window(self);
}

bool mgl_window_is_open(const mgl_window *self) {
    return self->open;
}

bool mgl_window_has_focus(const mgl_window *self) {
    return self->focused;
}

bool mgl_window_is_key_pressed(const mgl_window *self, mgl_key key) {
    (void)self;
    if(key < 0 || key >= __MGL_NUM_KEYS__)
        return false;

    const UINT vk = mgl_key_to_vk(key);
    if(vk == 0)
        return false;
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

bool mgl_window_is_mouse_button_pressed(const mgl_window *self, mgl_mouse_button button) {
    (void)self;
    int vk = 0;
    switch(button) {
        case MGL_BUTTON_LEFT:     vk = VK_LBUTTON; break;
        case MGL_BUTTON_RIGHT:    vk = VK_RBUTTON; break;
        case MGL_BUTTON_MIDDLE:   vk = VK_MBUTTON; break;
        case MGL_BUTTON_XBUTTON1: vk = VK_XBUTTON1; break;
        case MGL_BUTTON_XBUTTON2: vk = VK_XBUTTON2; break;
        default: return false;
    }
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

mgl_window_handle mgl_window_get_system_handle(const mgl_window *self) {
    WindowImpl *impl = (WindowImpl*)self->impl;
    return impl ? (mgl_window_handle)impl->hwnd : NULL;
}

void mgl_window_close(mgl_window *self) {
    WindowImpl *impl = (WindowImpl*)self->impl;
    if(!impl)
        return;
    hide_window(self);

    mgl_context *context = mgl_get_context();
    if(impl->layered)
        destroy_layered_resources(impl, context);

    if(impl->owns_gl_context && impl->hglrc && impl->hglrc == share_root_context) {
        self->open = false;
        return;
    }

    if(impl->owns_gl_context && impl->hglrc && impl->hglrc != share_root_context) {
        wglMakeCurrent(NULL, NULL);
        wglDeleteContext(impl->hglrc);
        impl->hglrc = NULL;
    }
    if(!impl->layered && impl->hdc && impl->hwnd) {
        ReleaseDC(impl->hwnd, impl->hdc);
        impl->hdc = NULL;
    }
    if(impl->hwnd && IsWindow(impl->hwnd)) {
        DestroyWindow(impl->hwnd);
        impl->hwnd = NULL;
    }
    if(share_root_context && share_root_hdc)
        wglMakeCurrent(share_root_hdc, share_root_context);
    self->open = false;
}

void mgl_window_set_title(mgl_window *self, const char *title) {
    WindowImpl *impl = (WindowImpl*)self->impl;
    if(!impl || !impl->hwnd || !title)
        return;
    impl->title = mglwin::utf8_to_wide(title);
    SetWindowTextW(impl->hwnd, impl->title.c_str());
}

void mgl_window_set_cursor_visible(mgl_window *self, bool visible) {
    WindowImpl *impl = (WindowImpl*)self->impl;
    if(!impl)
        return;
    impl->cursor_visible = visible;
    if(!visible)
        SetCursor(NULL);
}

void mgl_window_set_framerate_limit(mgl_window *self, int fps) {
    if(fps <= 0)
        self->frame_time_limit = 0.0;
    else
        self->frame_time_limit = 1.0 / (double)fps;
}

void mgl_window_set_vsync_enabled(mgl_window *self, bool enabled) {
    WindowImpl *impl = (WindowImpl*)self->impl;
    self->vsync_enabled = enabled;
    if(impl && impl->swap_interval)
        impl->swap_interval(enabled ? 1 : 0);
}

bool mgl_window_is_vsync_enabled(const mgl_window *self) {
    return self->vsync_enabled;
}

void mgl_window_set_fullscreen(mgl_window *self, bool fullscreen) {
    if(!self->impl)
        return;
    set_fullscreen_geometry(self, fullscreen);
}

bool mgl_window_is_fullscreen(const mgl_window *self) {
    WindowImpl *impl = (WindowImpl*)self->impl;
    return impl ? impl->fullscreen : false;
}

void mgl_window_set_low_latency(mgl_window *self, bool low_latency) {
    self->low_latency = low_latency;
}

bool mgl_window_is_low_latency_enabled(const mgl_window *self) {
    return self->low_latency;
}

void mgl_window_set_position(mgl_window *self, mgl_vec2i position) {
    WindowImpl *impl = (WindowImpl*)self->impl;
    if(!impl || !impl->hwnd)
        return;
    self->pos = position;
    SetWindowPos(impl->hwnd, NULL, position.x, position.y, 0, 0,
        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    update_frame_time_limit_monitor(self);
}

void mgl_window_set_size(mgl_window *self, mgl_vec2i size) {
    WindowImpl *impl = (WindowImpl*)self->impl;
    if(!impl || !impl->hwnd)
        return;
    int width = size.x;
    int height = size.y;
    clamp_client_size(self, width, height);
    SetWindowPos(impl->hwnd, NULL, 0, 0, width, height,
        SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void mgl_window_set_size_limits(mgl_window *self, mgl_vec2i minimum, mgl_vec2i maximum) {
    WindowImpl *impl = (WindowImpl*)self->impl;
    if(!impl)
        return;
    impl->min_size = minimum;
    impl->max_size = maximum;
}

/* Clipboard helpers used by both the window and the static mgl::Clipboard API. */
static bool open_clipboard_retry(HWND owner) {
    for(int i = 0; i < 20; ++i) {
        if(OpenClipboard(owner))
            return true;
        Sleep(1);
    }
    return false;
}

static bool set_clipboard_utf8(HWND owner, const char *str, size_t size) {
    const std::wstring wide = mglwin::utf8_to_wide(std::string_view(str ? str : "", size));
    const size_t bytes = (wide.size() + 1) * sizeof(wchar_t);

    if(!open_clipboard_retry(owner))
        return false;

    bool success = false;
    if(EmptyClipboard()) {
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if(memory) {
            void *locked = GlobalLock(memory);
            if(locked) {
                memcpy(locked, wide.c_str(), bytes);
                GlobalUnlock(memory);
                if(SetClipboardData(CF_UNICODETEXT, memory)) {
                    memory = NULL; /* owned by the clipboard now */
                    success = true;
                }
            }
            if(memory)
                GlobalFree(memory);
        }
    }

    CloseClipboard();
    return success;
}

static bool get_clipboard_utf8(HWND owner, std::string &result) {
    if(!open_clipboard_retry(owner))
        return false;

    bool success = false;
    if(IsClipboardFormatAvailable(CF_UNICODETEXT) && GetClipboardData(CF_UNICODETEXT)) {
        HANDLE handle = GetClipboardData(CF_UNICODETEXT);
        const wchar_t *locked = (const wchar_t*)GlobalLock(handle);
        if(locked) {
            const size_t max_chars = GlobalSize(handle) / sizeof(wchar_t);
            size_t length = 0;
            while(length < max_chars && locked[length] != L'\0')
                ++length;
            result = mglwin::wide_to_utf8(locked, (int)length);
            GlobalUnlock(handle);
            success = true;
        }
    }

    CloseClipboard();
    return success;
}

void mgl_window_set_clipboard(mgl_window *self, const char *str, size_t size) {
    WindowImpl *impl = (WindowImpl*)self->impl;
    set_clipboard_utf8(impl ? impl->hwnd : NULL, str, size);
}

bool mgl_window_get_clipboard(mgl_window *self, mgl_clipboard_callback callback, void *userdata, uint32_t clipboard_types) {
    (void)self;
    if(!callback || !(clipboard_types & MGL_CLIPBOARD_TYPE_STRING))
        return false;

    std::string text;
    if(!get_clipboard_utf8(NULL, text))
        return false;

    return callback((const unsigned char*)text.data(), text.size(), MGL_CLIPBOARD_TYPE_STRING, userdata);
}

typedef struct {
    char **str;
    size_t *size;
} ClipboardStringCallbackData;

static bool clipboard_copy_string_callback(const unsigned char *data, size_t size, mgl_clipboard_type clipboard_type, void *userdata) {
    ClipboardStringCallbackData *callback_data = (ClipboardStringCallbackData*)userdata;
    if(clipboard_type != MGL_CLIPBOARD_TYPE_STRING) {
        free(*callback_data->str);
        *callback_data->str = NULL;
        *callback_data->size = 0;
        return false;
    }

    char *new_data = (char*)realloc(*callback_data->str, *callback_data->size + size);
    if(!new_data) {
        free(*callback_data->str);
        *callback_data->str = NULL;
        *callback_data->size = 0;
        return false;
    }

    memcpy(new_data + *callback_data->size, data, size);
    *callback_data->str = new_data;
    *callback_data->size += size;
    return true;
}

bool mgl_window_get_clipboard_string(mgl_window *self, char **str, size_t *size) {
    if(!str || !size)
        return false;

    *str = NULL;
    *size = 0;

    ClipboardStringCallbackData callback_data;
    callback_data.str = str;
    callback_data.size = size;
    const bool success = mgl_window_get_clipboard(self, clipboard_copy_string_callback, &callback_data, MGL_CLIPBOARD_TYPE_STRING);
    if(!success) {
        free(*str);
        *str = NULL;
        *size = 0;
    }
    return success;
}

void mgl_window_set_key_repeat_enabled(mgl_window *self, bool enabled) {
    self->key_repeat_enabled = enabled;
}

void mgl_window_flush(mgl_window *self) {
    (void)self;
    mgl_context *context = mgl_get_context();
    if(context->gl.glFlush)
        context->gl.glFlush();
    GdiFlush();
}

void* mgl_window_get_egl_display(mgl_window *self) {
    (void)self;
    return NULL;
}

void* mgl_window_get_egl_context(mgl_window *self) {
    (void)self;
    return NULL;
}

void mgl_window_for_each_active_monitor_output(mgl_window *self, mgl_active_monitor_callback callback, void *userdata) {
    if(!callback)
        return;
    for(int i = 0; i < self->num_monitors; ++i)
        callback(&self->monitors[i], userdata);
}

/* ---- Function pointer table -------------------------------------------------
   The original mgl window is a vtable. The generic mgl_window_* wrappers call
   through it. We install the vtable lazily so the public struct keeps its
   documented shape. */

static void win32_deinit(mgl_window *self) { destroy_window(self); }
static void win32_close(mgl_window *self) { mgl_window_close(self); }
static bool win32_poll_event(mgl_window *self, mgl_event *event) { return mgl_window_poll_event(self, event); }
static bool win32_inject_x11_event(mgl_window *self, XEvent *xev, mgl_event *event) { return mgl_window_inject_x11_event(self, xev, event); }
static void win32_swap_buffers(mgl_window *self) {
    WindowImpl *impl = (WindowImpl*)self->impl;
    if(!impl)
        return;

    if(impl->layered) {
        mgl_context *context = mgl_get_context();
        if(!impl->hwnd || !impl->layered_dc || !impl->layered_bits || !impl->fbo ||
           self->size.x <= 0 || self->size.y <= 0 || !context->gl.glReadPixels)
            return;

        if(share_root_context && share_root_hdc && wglGetCurrentContext() != share_root_context)
            wglMakeCurrent(share_root_hdc, share_root_context);
        if(context->gl.glBindFramebuffer)
            context->gl.glBindFramebuffer(GL_FRAMEBUFFER, impl->fbo);

        context->gl.glReadPixels(0, 0, self->size.x, self->size.y, GL_BGRA_EXT, GL_UNSIGNED_BYTE, impl->layered_bits);

        /* AC_SRC_ALPHA requires premultiplied color channels <= alpha. */
        uint8_t *pixels = (uint8_t*)impl->layered_bits;
        const size_t pixel_count = (size_t)self->size.x * (size_t)self->size.y;
        for(size_t i = 0; i < pixel_count; ++i) {
            uint8_t *px = pixels + i * 4u;
            const uint8_t a = px[3];
            if(px[0] > a) px[0] = a;
            if(px[1] > a) px[1] = a;
            if(px[2] > a) px[2] = a;
        }

        const char *dump_path = getenv("SGSR_UI_DUMP_FRAME");
        if(dump_path && *dump_path) {
            ++impl->dump_counter;
            if(!impl->dumped_frame || (impl->dump_counter % 15) == 0) {
                impl->dumped_frame = true;
                dump_layered_bmp(dump_path, self->size.x, self->size.y, impl->layered_bits);
            }
        }

        POINT pt_dst = { self->pos.x, self->pos.y };
        SIZE wnd_size = { self->size.x, self->size.y };
        POINT pt_src = { 0, 0 };
        BLENDFUNCTION blend = {};
        blend.BlendOp = AC_SRC_OVER;
        blend.SourceConstantAlpha = 255;
        blend.AlphaFormat = AC_SRC_ALPHA;
        UpdateLayeredWindow(impl->hwnd, NULL, &pt_dst, &wnd_size, impl->layered_dc, &pt_src, 0, &blend, ULW_ALPHA);
        return;
    }

    if(impl->hdc)
        SwapBuffers(impl->hdc);
}
static void win32_set_visible(mgl_window *self, bool visible) { mgl_window_set_visible(self, visible); }
static bool win32_is_key_pressed(const mgl_window *self, mgl_key key) { return mgl_window_is_key_pressed(self, key); }
static bool win32_is_mouse_button_pressed(const mgl_window *self, mgl_mouse_button button) { return mgl_window_is_mouse_button_pressed(self, button); }
static void win32_set_title(mgl_window *self, const char *title) { mgl_window_set_title(self, title); }
static void win32_set_cursor_visible(mgl_window *self, bool visible) { mgl_window_set_cursor_visible(self, visible); }
static void win32_set_vsync_enabled(mgl_window *self, bool enabled) { mgl_window_set_vsync_enabled(self, enabled); }
static bool win32_is_vsync_enabled(const mgl_window *self) { return mgl_window_is_vsync_enabled(self); }
static void win32_set_fullscreen(mgl_window *self, bool fullscreen) { mgl_window_set_fullscreen(self, fullscreen); }
static bool win32_is_fullscreen(const mgl_window *self) { return mgl_window_is_fullscreen(self); }
static void win32_set_position(mgl_window *self, mgl_vec2i position) { mgl_window_set_position(self, position); }
static void win32_set_size(mgl_window *self, mgl_vec2i size) { mgl_window_set_size(self, size); }
static void win32_set_size_limits(mgl_window *self, mgl_vec2i minimum, mgl_vec2i maximum) { mgl_window_set_size_limits(self, minimum, maximum); }
static void win32_set_clipboard(mgl_window *self, const char *str, size_t size) { mgl_window_set_clipboard(self, str, size); }
static bool win32_get_clipboard(mgl_window *self, mgl_clipboard_callback callback, void *userdata, uint32_t clipboard_types) { return mgl_window_get_clipboard(self, callback, userdata, clipboard_types); }
static void win32_set_key_repeat_enabled(mgl_window *self, bool enabled) { mgl_window_set_key_repeat_enabled(self, enabled); }
static void win32_flush(mgl_window *self) { mgl_window_flush(self); }
static void* win32_get_egl_display(mgl_window *self) { return mgl_window_get_egl_display(self); }
static void* win32_get_egl_context(mgl_window *self) { return mgl_window_get_egl_context(self); }
static void win32_for_each_active_monitor_output(mgl_window *self, mgl_active_monitor_callback callback, void *userdata) { mgl_window_for_each_active_monitor_output(self, callback, userdata); }
static mgl_window_handle win32_get_system_handle(const mgl_window *self) { return mgl_window_get_system_handle(self); }

/* Installed after creation by mgl_window_create/mgl_window_init_from_existing_window. */
void mgl_window_win32_install_vtable(mgl_window *self) {
    self->get_system_handle = win32_get_system_handle;
    self->deinit = win32_deinit;
    self->close = win32_close;
    self->poll_event = win32_poll_event;
    self->inject_x11_event = win32_inject_x11_event;
    self->swap_buffers = win32_swap_buffers;
    self->set_visible = win32_set_visible;
    self->is_key_pressed = win32_is_key_pressed;
    self->is_mouse_button_pressed = win32_is_mouse_button_pressed;
    self->set_title = win32_set_title;
    self->set_cursor_visible = win32_set_cursor_visible;
    self->set_vsync_enabled = win32_set_vsync_enabled;
    self->is_vsync_enabled = win32_is_vsync_enabled;
    self->set_fullscreen = win32_set_fullscreen;
    self->is_fullscreen = win32_is_fullscreen;
    self->set_position = win32_set_position;
    self->set_size = win32_set_size;
    self->set_size_limits = win32_set_size_limits;
    self->set_clipboard = win32_set_clipboard;
    self->get_clipboard = win32_get_clipboard;
    self->set_key_repeat_enabled = win32_set_key_repeat_enabled;
    self->flush = win32_flush;
    self->get_egl_display = win32_get_egl_display;
    self->get_egl_context = win32_get_egl_context;
    self->for_each_active_monitor_output = win32_for_each_active_monitor_output;
}

} // extern "C"
