#ifdef _WIN32

#include "../include/NotificationPopup.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <ole2.h>
#include <objidl.h>
#include <algorithm>
using std::min;
using std::max;
#include <gdiplus.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace gsr {

namespace {

constexpr const wchar_t *POPUP_WND_CLASS = L"SourisGSR_NotificationPopupClass";
constexpr int POPUP_WIDTH = 380;
constexpr int POPUP_HEIGHT = 78;
constexpr int POPUP_MARGIN = 24;
constexpr double FADE_IN_SECONDS = 0.16;
constexpr double FADE_OUT_SECONDS = 0.25;

std::wstring utf8_to_wide(const std::string &utf8) {
    if (utf8.empty())
        return std::wstring();
    const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0)
        return std::wstring();
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
}

void add_rounded_rect_path(Gdiplus::GraphicsPath &path, float x, float y, float w, float h, float r) {
    const float d = r * 2.0f;
    if (r <= 0.5f) {
        path.AddRectangle(Gdiplus::RectF(x, y, w, h));
        return;
    }
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

LRESULT CALLBACK PopupWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_MOUSEACTIVATE)
        return MA_NOACTIVATE;
    if (msg == WM_NCHITTEST)
        return HTTRANSPARENT;
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

struct GdiplusSession {
    ULONG_PTR token = 0;
    bool ok = false;

    GdiplusSession() {
        Gdiplus::GdiplusStartupInput input;
        ok = (Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok);
    }
    ~GdiplusSession() {
        if (ok) {
            Gdiplus::GdiplusShutdown(token);
            token = 0;
            ok = false;
        }
    }
};

} // namespace

struct NotificationPopup::Impl {
    GdiplusSession gdiplus;
    HWND hwnd = NULL;
    bool class_registered = false;
    bool visible = false;
    double timeout_seconds = 5.0;
    uint8_t current_alpha = 255;
    std::chrono::steady_clock::time_point show_time;
    NotificationPopupOptions current_options;

    bool ensure_window();
    void destroy_window();
    void render_layered(uint8_t global_alpha);
    void compute_position(int &x_out, int &y_out) const;
};

bool NotificationPopup::Impl::ensure_window() {
    if (hwnd && IsWindow(hwnd))
        return true;

    HINSTANCE hInstance = GetModuleHandleW(NULL);
    if (!class_registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(WNDCLASSEXW);
        wc.lpfnWndProc = PopupWndProc;
        wc.hInstance = hInstance;
        wc.lpszClassName = POPUP_WND_CLASS;
        if (RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
            class_registered = true;
        }
    }

    // Anti-cheat-safe compact toast: WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT.
    // Never uses SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE) and never steals focus.
    const DWORD ex_style = WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT;
    int x = 0;
    int y = 0;
    compute_position(x, y);

    hwnd = CreateWindowExW(
        ex_style,
        POPUP_WND_CLASS,
        L"SourisGSR_Toast",
        WS_POPUP,
        x, y, POPUP_WIDTH, POPUP_HEIGHT,
        NULL,
        NULL,
        hInstance,
        NULL
    );
    return hwnd != NULL;
}

void NotificationPopup::Impl::destroy_window() {
    if (hwnd) {
        ShowWindow(hwnd, SW_HIDE);
        DestroyWindow(hwnd);
        hwnd = NULL;
    }
    if (class_registered) {
        UnregisterClassW(POPUP_WND_CLASS, GetModuleHandleW(NULL));
        class_registered = false;
    }
    visible = false;
}

struct FindMonitorData {
    const std::string *monitor_name = nullptr;
    RECT work_area{};
    bool found = false;
};

static BOOL CALLBACK find_popup_monitor(HMONITOR monitor, HDC, LPRECT, LPARAM lparam) {
    FindMonitorData *data = reinterpret_cast<FindMonitorData*>(lparam);
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info))
        return TRUE;

    if (data->monitor_name && !data->monitor_name->empty()) {
        const std::wstring wanted = utf8_to_wide(*data->monitor_name);
        if (_wcsicmp(info.szDevice, wanted.c_str()) != 0)
            return TRUE;
    }

    data->work_area = info.rcWork;
    data->found = true;
    return FALSE;
}

void NotificationPopup::Impl::compute_position(int &x_out, int &y_out) const {
    FindMonitorData data;
    data.monitor_name = &current_options.monitor_name;

    // Use the requested monitor first, then the monitor under the cursor and
    // finally the primary monitor.
    if (!current_options.monitor_name.empty())
        EnumDisplayMonitors(NULL, NULL, find_popup_monitor, reinterpret_cast<LPARAM>(&data));

    if (!data.found) {
        POINT cursor_position{};
        GetCursorPos(&cursor_position);
        const HMONITOR monitor = MonitorFromPoint(cursor_position, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (monitor && GetMonitorInfoW(monitor, &info))
            data.work_area = info.rcWork;
        else
            SystemParametersInfoW(SPI_GETWORKAREA, 0, &data.work_area, 0);
    }

    x_out = data.work_area.right - POPUP_WIDTH - POPUP_MARGIN;
    y_out = data.work_area.top + POPUP_MARGIN;
}

void NotificationPopup::Impl::render_layered(uint8_t global_alpha) {
    if (!hwnd || !gdiplus.ok)
        return;

    HDC screen_dc = GetDC(NULL);
    if (!screen_dc)
        return;

    HDC mem_dc = CreateCompatibleDC(screen_dc);
    if (!mem_dc) {
        ReleaseDC(NULL, screen_dc);
        return;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = POPUP_WIDTH;
    bmi.bmiHeader.biHeight = -POPUP_HEIGHT; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void *bits = nullptr;
    HBITMAP dib = CreateDIBSection(screen_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        if (dib) DeleteObject(dib);
        DeleteDC(mem_dc);
        ReleaseDC(NULL, screen_dc);
        return;
    }

    std::memset(bits, 0, static_cast<size_t>(POPUP_WIDTH) * POPUP_HEIGHT * 4);
    HGDIOBJ old_bmp = SelectObject(mem_dc, dib);

    {
        Gdiplus::Graphics g(mem_dc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

        const float radius = current_options.rounded_corners ? 12.0f : 0.0f;
        Gdiplus::GraphicsPath bg_path;
        add_rounded_rect_path(bg_path, 1.0f, 1.0f, static_cast<float>(POPUP_WIDTH - 2), static_cast<float>(POPUP_HEIGHT - 2), radius);

        // Dark, high-opacity ShadowPlay-style card. Alpha is kept in the
        // 240-245 range (0.94-0.96) so the desktop doesn't bleed through.
        Gdiplus::SolidBrush bg_brush(Gdiplus::Color(242, 18, 20, 24));
        g.FillPath(&bg_brush, &bg_path);

        // Subtle border
        Gdiplus::Pen border_pen(Gdiplus::Color(72, 255, 255, 255), 1.0f);
        g.DrawPath(&border_pen, &bg_path);

        // Left accent stripe
        const auto &ac = current_options.accent_color;
        Gdiplus::SolidBrush accent_brush(Gdiplus::Color(255, ac.r, ac.g, ac.b));
        Gdiplus::GraphicsPath accent_path;
        add_rounded_rect_path(accent_path, 10.0f, 14.0f, 4.0f, static_cast<float>(POPUP_HEIGHT - 28), 2.0f);
        g.FillPath(&accent_brush, &accent_path);

        float text_x = 24.0f;
        if (!current_options.icon_path.empty()) {
            const std::wstring wicon = utf8_to_wide(current_options.icon_path);
            if (!wicon.empty()) {
                Gdiplus::Bitmap icon_bmp(wicon.c_str());
                if (icon_bmp.GetLastStatus() == Gdiplus::Ok) {
                    g.DrawImage(&icon_bmp, Gdiplus::RectF(22.0f, 19.0f, 40.0f, 40.0f));
                    text_x = 72.0f;
                }
            }
        }

        Gdiplus::FontFamily font_family(L"Segoe UI");
        Gdiplus::Font title_font(&font_family, 13.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font msg_font(&font_family, 12.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);

        // Text is drawn at full opacity; only the global fade may dim it.
        Gdiplus::SolidBrush title_brush(Gdiplus::Color(255, 245, 247, 250));
        Gdiplus::SolidBrush msg_brush(Gdiplus::Color(255, 215, 222, 232));

        Gdiplus::StringFormat fmt;
        fmt.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
        fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

        const std::wstring wtitle = utf8_to_wide(current_options.title.empty() ? "SourisGSR" : current_options.title);
        const std::wstring wmsg = utf8_to_wide(current_options.message);

        const float text_w = static_cast<float>(POPUP_WIDTH) - text_x - 16.0f;
        g.DrawString(wtitle.c_str(), -1, &title_font, Gdiplus::RectF(text_x, 15.0f, text_w, 22.0f), &fmt, &title_brush);
        if (!wmsg.empty()) {
            g.DrawString(wmsg.c_str(), -1, &msg_font, Gdiplus::RectF(text_x, 38.0f, text_w, 24.0f), &fmt, &msg_brush);
        }
    }

    int px = 0, py = 0;
    compute_position(px, py);
    POINT dst_pos{px, py};
    SIZE wnd_size{POPUP_WIDTH, POPUP_HEIGHT};
    POINT src_pos{0, 0};
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.BlendFlags = 0;
    blend.SourceConstantAlpha = global_alpha;
    blend.AlphaFormat = AC_SRC_ALPHA;

    UpdateLayeredWindow(hwnd, screen_dc, &dst_pos, &wnd_size, mem_dc, &src_pos, 0, &blend, ULW_ALPHA);

    SelectObject(mem_dc, old_bmp);
    DeleteObject(dib);
    DeleteDC(mem_dc);
    ReleaseDC(NULL, screen_dc);
}

NotificationPopup::NotificationPopup(struct wl_display *wayland_dpy)
    : impl(std::make_unique<Impl>()) {
    (void)wayland_dpy;
}

NotificationPopup::~NotificationPopup() {
    if (impl)
        impl->destroy_window();
}

bool NotificationPopup::show(const NotificationPopupOptions &options) {
    if (!impl)
        return false;

    impl->current_options = options;
    if (!impl->ensure_window())
        return false;

    if (impl->hwnd) {
        int x = 0;
        int y = 0;
        impl->compute_position(x, y);
        SetWindowPos(impl->hwnd, HWND_TOPMOST, x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
    }

    impl->timeout_seconds = std::max(0.5, options.timeout_seconds);
    impl->show_time = std::chrono::steady_clock::now();
    impl->visible = true;
    // Start fully transparent and let update() fade the card in to full opacity.
    impl->current_alpha = 0;

    impl->render_layered(impl->current_alpha);
    ShowWindow(impl->hwnd, SW_SHOWNOACTIVATE);
    return true;
}

void NotificationPopup::hide() {
    if (!impl)
        return;
    impl->visible = false;
    if (impl->hwnd && IsWindow(impl->hwnd)) {
        ShowWindow(impl->hwnd, SW_HIDE);
    }
}

void NotificationPopup::update() {
    if (!impl || !impl->visible)
        return;

    MSG msg;
    while (PeekMessageW(&msg, impl->hwnd, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    const auto now = std::chrono::steady_clock::now();
    const double elapsed = std::chrono::duration<double>(now - impl->show_time).count();

    // Hold at full opacity for timeout_seconds, then fade out. The window is
    // only hidden once the fade-out has actually finished (previously the
    // timeout check hid it before the fade-out branch could ever run).
    if (elapsed >= impl->timeout_seconds + FADE_OUT_SECONDS) {
        hide();
        return;
    }

    double alpha_norm = 1.0;
    if (elapsed < FADE_IN_SECONDS) {
        alpha_norm = elapsed / FADE_IN_SECONDS;
    } else if (elapsed >= impl->timeout_seconds) {
        alpha_norm = 1.0 - (elapsed - impl->timeout_seconds) / FADE_OUT_SECONDS;
    }
    alpha_norm = std::clamp(alpha_norm, 0.0, 1.0);

    const uint8_t target_alpha = static_cast<uint8_t>(std::clamp(alpha_norm * 255.0, 0.0, 255.0));
    if (target_alpha != impl->current_alpha) {
        impl->current_alpha = target_alpha;
        impl->render_layered(target_alpha);
    }
}

bool NotificationPopup::is_visible() const {
    return impl && impl->visible;
}

} // namespace gsr

#endif // _WIN32
