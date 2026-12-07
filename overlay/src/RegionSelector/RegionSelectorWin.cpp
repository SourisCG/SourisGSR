#ifdef _WIN32

#include "../../include/RegionSelector/RegionSelectorWin.hpp"
#include "../../include/Win32Compat.hpp"
#include <windowsx.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <string>

namespace gsr {
    static const wchar_t *REGION_SELECTOR_CLASS = L"SourisGSR_RegionSelectorClass";

    static BYTE color_component(float value) {
        return (BYTE)std::clamp((int)value, 0, 255);
    }

    RegionSelectorWin::RegionSelectorWin() = default;

    RegionSelectorWin::~RegionSelectorWin() {
        destroy_window();
    }

    LRESULT CALLBACK RegionSelectorWin::WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
        if(msg == WM_NCCREATE) {
            CREATESTRUCTW *create_struct = (CREATESTRUCTW*)lparam;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)create_struct->lpCreateParams);
            return TRUE;
        }

        RegionSelectorWin *self = (RegionSelectorWin*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        if(!self)
            return DefWindowProcW(hwnd, msg, wparam, lparam);

        switch(msg) {
            case WM_LBUTTONDOWN: {
                SetCapture(hwnd);
                self->begin_drag(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
                return 0;
            }
            case WM_MOUSEMOVE: {
                if(self->dragging)
                    self->update_drag(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
                return 0;
            }
            case WM_LBUTTONUP: {
                if(GetCapture() == hwnd)
                    ReleaseCapture();
                self->finish_drag(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
                return 0;
            }
            case WM_RBUTTONUP:
            case WM_MBUTTONUP: {
                self->canceled = true;
                self->destroy_window();
                return 0;
            }
            case WM_KEYDOWN: {
                if(wparam == VK_ESCAPE) {
                    self->canceled = true;
                    self->destroy_window();
                }
                return 0;
            }
            case WM_PAINT: {
                PAINTSTRUCT paint_struct{};
                HDC dc = BeginPaint(hwnd, &paint_struct);
                self->paint(dc);
                EndPaint(hwnd, &paint_struct);
                return 0;
            }
            case WM_ERASEBKGND:
                return 1;
            default:
                break;
        }

        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }

    bool RegionSelectorWin::start(SelectionType type, mgl::Color color) {
        if(started)
            return false;

        selection_type = type;
        border_color = color;
        selected = false;
        canceled = false;
        dragging = false;
        region = Region{};
        selected_window_target.clear();

        HINSTANCE instance = GetModuleHandleW(NULL);
        if(!class_registered) {
            WNDCLASSEXW window_class{};
            window_class.cbSize = sizeof(window_class);
            window_class.lpfnWndProc = WndProc;
            window_class.hInstance = instance;
            window_class.lpszClassName = REGION_SELECTOR_CLASS;
            window_class.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_CROSS);
            if(RegisterClassExW(&window_class) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS)
                class_registered = true;
        }

        virtual_origin.x = GetSystemMetrics(SM_XVIRTUALSCREEN);
        virtual_origin.y = GetSystemMetrics(SM_YVIRTUALSCREEN);
        const int virtual_width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        const int virtual_height = GetSystemMetrics(SM_CYVIRTUALSCREEN);

        hwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
            REGION_SELECTOR_CLASS,
            L"SourisGSR Region Selector",
            WS_POPUP,
            virtual_origin.x,
            virtual_origin.y,
            virtual_width,
            virtual_height,
            NULL,
            NULL,
            instance,
            this
        );
        if(!hwnd) {
            fprintf(stderr, "gsr-ui error: failed to create the region selector window, error: %lu\n", (unsigned long)GetLastError());
            started = false;
            return false;
        }

        SetLayeredWindowAttributes(hwnd, 0, 110, LWA_ALPHA);
        ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);
        SetForegroundWindow(hwnd);
        SetFocus(hwnd);
        started = true;
        return true;
    }

    void RegionSelectorWin::destroy_window() {
        if(hwnd) {
            if(GetCapture() == hwnd)
                ReleaseCapture();
            DestroyWindow(hwnd);
            hwnd = NULL;
        }
        started = false;
        dragging = false;
    }

    void RegionSelectorWin::stop() {
        destroy_window();
    }

    void RegionSelectorWin::cancel() {
        canceled = true;
        destroy_window();
    }

    bool RegionSelectorWin::is_started() const {
        return started;
    }

    bool RegionSelectorWin::failed() const {
        return false;
    }

    void RegionSelectorWin::begin_drag(int x, int y) {
        if(selection_type == SelectionType::WINDOW) {
            pick_window_at(x, y);
            return;
        }

        dragging = true;
        drag_start.x = x;
        drag_start.y = y;
        drag_current = drag_start;
        InvalidateRect(hwnd, NULL, FALSE);
    }

    void RegionSelectorWin::update_drag(int x, int y) {
        drag_current.x = x;
        drag_current.y = y;
        InvalidateRect(hwnd, NULL, FALSE);
    }

    void RegionSelectorWin::finish_drag(int x, int y) {
        if(selection_type == SelectionType::WINDOW) {
            pick_window_at(x, y);
            return;
        }

        if(!dragging)
            return;

        dragging = false;
        drag_current.x = x;
        drag_current.y = y;

        const int left = std::min(drag_start.x, drag_current.x);
        const int top = std::min(drag_start.y, drag_current.y);
        const int right = std::max(drag_start.x, drag_current.x);
        const int bottom = std::max(drag_start.y, drag_current.y);

        region.pos = mgl::vec2i{virtual_origin.x + left, virtual_origin.y + top};
        region.size = mgl::vec2i{right - left, bottom - top};
        if(region.size.x <= 2 || region.size.y <= 2) {
            canceled = true;
        } else {
            selected = true;
        }

        destroy_window();
    }

    void RegionSelectorWin::pick_window_at(int x, int y) {
        // Hide the fullscreen selector first, otherwise WindowFromPoint
        // returns the selector itself.
        if(hwnd)
            ShowWindow(hwnd, SW_HIDE);

        POINT screen_point{virtual_origin.x + x, virtual_origin.y + y};
        const HWND window = WindowFromPoint(screen_point);
        if(!window) {
            canceled = true;
            destroy_window();
            return;
        }

        HWND root = GetAncestor(window, GA_ROOT);
        if(!root)
            root = window;

        RECT rect{};
        if(!GetWindowRect(root, &rect) || rect.right <= rect.left || rect.bottom <= rect.top) {
            canceled = true;
            destroy_window();
            return;
        }

        region.pos = mgl::vec2i{rect.left, rect.top};
        region.size = mgl::vec2i{rect.right - rect.left, rect.bottom - rect.top};
        selected_window_target = "window:" + std::to_string((unsigned long long)(uintptr_t)root);
        selected = true;
        destroy_window();
    }

    void RegionSelectorWin::paint(HDC dc) {
        RECT client_rect{};
        GetClientRect(hwnd, &client_rect);

        HBRUSH background = CreateSolidBrush(RGB(0, 0, 0));
        FillRect(dc, &client_rect, background);
        DeleteObject(background);

        if(!dragging)
            return;

        const int left = std::min(drag_start.x, drag_current.x);
        const int top = std::min(drag_start.y, drag_current.y);
        const int right = std::max(drag_start.x, drag_current.x);
        const int bottom = std::max(drag_start.y, drag_current.y);

        HPEN pen = CreatePen(PS_SOLID, 2, RGB(color_component(border_color.r), color_component(border_color.g), color_component(border_color.b)));
        HGDIOBJ old_pen = SelectObject(dc, pen);
        HGDIOBJ old_brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Rectangle(dc, left, top, right, bottom);
        SelectObject(dc, old_brush);
        SelectObject(dc, old_pen);
        DeleteObject(pen);

        char size_text[64];
        snprintf(size_text, sizeof(size_text), "%dx%d", right - left, bottom - top);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        TextOutA(dc, left + 6, top + 6, size_text, (int)strlen(size_text));
    }

    void RegionSelectorWin::handle_event(void *) {
        if(!hwnd)
            return;

        MSG msg;
        while(PeekMessageW(&msg, hwnd, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    bool RegionSelectorWin::take_selection() {
        if(!selected)
            return false;
        selected = false;
        return true;
    }

    bool RegionSelectorWin::take_canceled() {
        if(!canceled)
            return false;
        canceled = false;
        return true;
    }

    Region RegionSelectorWin::get_region_selection(struct wl_display *) const {
        return region;
    }

    RegionSelector::SelectionType RegionSelectorWin::get_selection_type() const {
        return selection_type;
    }
}

#endif
