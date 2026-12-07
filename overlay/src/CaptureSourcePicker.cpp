#include "../include/CaptureSourcePicker.hpp"

#ifdef _WIN32

#include <commctrl.h>
#include <dwmapi.h>
#include <algorithm>
#include <cstdio>

namespace gsr {
    namespace {
        constexpr wchar_t PICKER_CLASS_NAME[] = L"SourisGSR_CaptureSourcePicker";
        constexpr int ID_REFRESH = 100;
        constexpr int ID_SELECT = 101;
        constexpr int ID_CANCEL = 102;
        constexpr int ID_LISTBOX = 103;

        std::wstring utf8_to_wide(const std::string &str) {
            if(str.empty())
                return std::wstring();
            const int size = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), (int)str.size(), nullptr, 0);
            if(size <= 0)
                return std::wstring();
            std::wstring result((size_t)size, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, str.c_str(), (int)str.size(), &result[0], size);
            return result;
        }

        std::string wide_to_utf8(const wchar_t *str, int size) {
            if(!str || size <= 0)
                return std::string();
            const int utf8_size = WideCharToMultiByte(CP_UTF8, 0, str, size, nullptr, 0, nullptr, nullptr);
            if(utf8_size <= 0)
                return std::string();
            std::string result((size_t)utf8_size, '\0');
            WideCharToMultiByte(CP_UTF8, 0, str, size, &result[0], utf8_size, nullptr, nullptr);
            return result;
        }

        std::string strip_control_chars(std::string value) {
            value.erase(std::remove(value.begin(), value.end(), '\r'), value.end());
            value.erase(std::remove(value.begin(), value.end(), '\n'), value.end());
            return value;
        }

        std::string item_label(const CaptureSourceItem &item) {
            if(!item.display_title.empty())
                return item.display_title;
            return item.target;
        }

        LRESULT CALLBACK listbox_subclass_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam, UINT_PTR id, DWORD_PTR ref_data) {
            (void)id;
            CaptureSourcePicker *picker = reinterpret_cast<CaptureSourcePicker *>(ref_data);
            if(msg == WM_KEYDOWN) {
                if(wparam == VK_ESCAPE) {
                    PostMessageW(GetParent(hwnd), WM_CLOSE, 0, 0);
                    return 0;
                }
                if(wparam == VK_RETURN) {
                    PostMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
                    return 0;
                }
            }
            if(msg == WM_NCDESTROY)
                RemoveWindowSubclass(hwnd, listbox_subclass_proc, id);
            (void)picker;
            return DefSubclassProc(hwnd, msg, wparam, lparam);
        }
    }

    std::string make_monitor_capture_target(const std::string &device_name) {
        return "monitor:" + device_name;
    }

    std::string make_window_capture_target(uint64_t hwnd) {
        return "window:" + std::to_string(hwnd);
    }

    bool capture_source_candidate_passes_filter(const CaptureSourceCandidate &candidate) {
        if(candidate.zero_size || candidate.width <= 0 || candidate.height <= 0)
            return false;
        if(candidate.title.empty())
            return false;
        if(candidate.kind == CaptureSourceKind::MONITOR)
            return !candidate.device_name.empty();
        return !candidate.own_process && candidate.visible && !candidate.tool_window && !candidate.cloaked;
    }

    std::vector<CaptureSourceItem> capture_sources_from_candidates(const std::vector<CaptureSourceCandidate> &candidates) {
        std::vector<CaptureSourceItem> items;
        items.reserve(candidates.size());
        for(const CaptureSourceCandidate &candidate : candidates) {
            if(!capture_source_candidate_passes_filter(candidate))
                continue;

            CaptureSourceItem item;
            item.kind = candidate.kind;
            if(candidate.kind == CaptureSourceKind::MONITOR)
                item.target = make_monitor_capture_target(candidate.device_name);
            else
                item.target = make_window_capture_target(candidate.hwnd);
            item.display_title = strip_control_chars(candidate.title);
            items.push_back(std::move(item));
        }
        return items;
    }

    std::vector<CaptureSourceCandidate> enumerate_capture_source_candidates() {
        std::vector<CaptureSourceCandidate> candidates;

        struct MonitorContext {
            std::vector<CaptureSourceCandidate> *out;
            int index;
        } monitor_context{&candidates, 0};

        EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
            MonitorContext *context = reinterpret_cast<MonitorContext *>(data);
            MONITORINFOEXW info{};
            info.cbSize = sizeof(info);
            if(!GetMonitorInfoW(monitor, &info))
                return TRUE;

            CaptureSourceCandidate candidate;
            candidate.kind = CaptureSourceKind::MONITOR;
            candidate.device_name = wide_to_utf8(info.szDevice, (int)wcslen(info.szDevice));
            candidate.width = info.rcMonitor.right - info.rcMonitor.left;
            candidate.height = info.rcMonitor.bottom - info.rcMonitor.top;
            candidate.title = "Pantalla " + std::to_string(context->index + 1) + ": " +
                std::to_string(candidate.width) + "x" + std::to_string(candidate.height) +
                (candidate.device_name.empty() ? "" : " (" + candidate.device_name + ")");
            ++context->index;
            context->out->push_back(std::move(candidate));
            return TRUE;
        }, reinterpret_cast<LPARAM>(&monitor_context));

        EnumWindows([](HWND hwnd, LPARAM data) -> BOOL {
            std::vector<CaptureSourceCandidate> *out = reinterpret_cast<std::vector<CaptureSourceCandidate> *>(data);

            DWORD process_id = 0;
            GetWindowThreadProcessId(hwnd, &process_id);

            const int title_length = GetWindowTextLengthW(hwnd);
            if(title_length <= 0)
                return TRUE;

            wchar_t title[512];
            const int copied = GetWindowTextW(hwnd, title, (int)(sizeof(title) / sizeof(title[0])));
            if(copied <= 0)
                return TRUE;

            RECT rect{};
            GetWindowRect(hwnd, &rect);

            DWORD cloaked = 0;
            DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));

            CaptureSourceCandidate candidate;
            candidate.kind = CaptureSourceKind::WINDOW;
            candidate.hwnd = (uint64_t)(uintptr_t)hwnd;
            candidate.title = wide_to_utf8(title, copied) + " (" +
                std::to_string(rect.right - rect.left) + "x" + std::to_string(rect.bottom - rect.top) + ")";
            candidate.width = rect.right - rect.left;
            candidate.height = rect.bottom - rect.top;
            candidate.own_process = process_id == GetCurrentProcessId();
            candidate.visible = IsWindowVisible(hwnd) != FALSE;
            candidate.tool_window = (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) != 0;
            candidate.cloaked = cloaked != 0;
            candidate.zero_size = candidate.width <= 0 || candidate.height <= 0;
            out->push_back(std::move(candidate));
            return TRUE;
        }, reinterpret_cast<LPARAM>(&candidates));

        return candidates;
    }

    std::vector<CaptureSourceItem> enumerate_capture_sources() {
        return capture_sources_from_candidates(enumerate_capture_source_candidates());
    }

    CaptureSourcePicker::CaptureSourcePicker() = default;

    CaptureSourcePicker::~CaptureSourcePicker() {
        if(hwnd_ && IsWindow(hwnd_))
            DestroyWindow(hwnd_);
    }

    void CaptureSourcePicker::ensure_class_registered() {
        if(class_registered_)
            return;

        WNDCLASSEXW window_class{};
        window_class.cbSize = sizeof(window_class);
        window_class.lpfnWndProc = WndProc;
        window_class.hInstance = GetModuleHandleW(nullptr);
        window_class.lpszClassName = PICKER_CLASS_NAME;
        window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        window_class.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        if(RegisterClassExW(&window_class) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS)
            class_registered_ = true;
    }

    bool CaptureSourcePicker::create(HWND owner, std::vector<CaptureSourceItem> items, bool enumerate_if_empty) {
        if(hwnd_ && IsWindow(hwnd_))
            return true;

        ensure_class_registered();
        if(!class_registered_)
            return false;

        if(items.empty() && enumerate_if_empty)
            items = enumerate_capture_sources();
        items_ = std::move(items);
        selection_.reset();
        owner_ = owner;

        const int screen_width = GetSystemMetrics(SM_CXSCREEN);
        const int screen_height = GetSystemMetrics(SM_CYSCREEN);
        const int width = std::min(760, screen_width > 100 ? screen_width - 80 : 760);
        const int height = std::min(520, screen_height > 100 ? screen_height - 80 : 520);
        const int x = owner ? 0 : std::max(0, (screen_width - width) / 2);
        const int y = owner ? 0 : std::max(0, (screen_height - height) / 2);

        hwnd_ = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
            PICKER_CLASS_NAME,
            L"Seleccionar pantalla o ventana",
            WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_SIZEBOX | WS_CLIPCHILDREN,
            x, y, width, height,
            owner, nullptr, GetModuleHandleW(nullptr), this);
        if(!hwnd_)
            return false;

        RECT client{};
        GetClientRect(hwnd_, &client);

        listbox_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
            0, 0, 0, 0, hwnd_, (HMENU)(INT_PTR)ID_LISTBOX, GetModuleHandleW(nullptr), nullptr);
        refresh_button_ = CreateWindowExW(0, L"BUTTON", L"Actualizar",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            0, 0, 0, 0, hwnd_, (HMENU)(INT_PTR)ID_REFRESH, GetModuleHandleW(nullptr), nullptr);
        select_button_ = CreateWindowExW(0, L"BUTTON", L"Seleccionar",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            0, 0, 0, 0, hwnd_, (HMENU)(INT_PTR)ID_SELECT, GetModuleHandleW(nullptr), nullptr);
        cancel_button_ = CreateWindowExW(0, L"BUTTON", L"Cancelar",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            0, 0, 0, 0, hwnd_, (HMENU)(INT_PTR)ID_CANCEL, GetModuleHandleW(nullptr), nullptr);

        if(!listbox_ || !refresh_button_ || !select_button_ || !cancel_button_) {
            DestroyWindow(hwnd_);
            hwnd_ = nullptr;
            return false;
        }

        const HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        SendMessageW(listbox_, WM_SETFONT, (WPARAM)font, TRUE);
        SendMessageW(refresh_button_, WM_SETFONT, (WPARAM)font, TRUE);
        SendMessageW(select_button_, WM_SETFONT, (WPARAM)font, TRUE);
        SendMessageW(cancel_button_, WM_SETFONT, (WPARAM)font, TRUE);
        SetWindowSubclass(listbox_, listbox_subclass_proc, 1, (DWORD_PTR)this);

        populate_list();
        layout_children();
        return true;
    }

    void CaptureSourcePicker::set_items(std::vector<CaptureSourceItem> items) {
        items_ = std::move(items);
        selection_.reset();
        populate_list();
    }

    void CaptureSourcePicker::refresh() {
        set_items(enumerate_capture_sources());
    }

    void CaptureSourcePicker::populate_list() {
        if(!listbox_ || !IsWindow(listbox_))
            return;

        SendMessageW(listbox_, LB_RESETCONTENT, 0, 0);
        for(size_t i = 0; i < items_.size(); ++i) {
            const std::wstring label = utf8_to_wide(item_label(items_[i]));
            const LRESULT index = SendMessageW(listbox_, LB_ADDSTRING, 0, (LPARAM)label.c_str());
            if(index != LB_ERR && index != LB_ERRSPACE)
                SendMessageW(listbox_, LB_SETITEMDATA, (WPARAM)index, (LPARAM)i);
        }

        if(!items_.empty())
            SendMessageW(listbox_, LB_SETCURSEL, 0, 0);
    }

    void CaptureSourcePicker::layout_children() {
        if(!hwnd_)
            return;

        RECT client{};
        GetClientRect(hwnd_, &client);
        const int button_height = 30;
        const int button_width = 120;
        const int margin = 12;
        const int gap = 8;
        const int bottom_y = client.bottom - margin - button_height;

        MoveWindow(listbox_, margin, margin,
            std::max<LONG>(0, client.right - margin * 2),
            std::max<LONG>(0, bottom_y - gap - margin), TRUE);

        MoveWindow(refresh_button_, margin, bottom_y, button_width, button_height, TRUE);
        MoveWindow(cancel_button_, client.right - margin - button_width, bottom_y, button_width, button_height, TRUE);
        MoveWindow(select_button_, client.right - margin - button_width * 2 - gap, bottom_y, button_width, button_height, TRUE);
    }

    void CaptureSourcePicker::show() {
        if(!hwnd_)
            return;

        ShowWindow(hwnd_, SW_SHOW);
        UpdateWindow(hwnd_);
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        BringWindowToTop(hwnd_);
        SetActiveWindow(hwnd_);
        SetForegroundWindow(hwnd_);
        SetFocus(listbox_);
    }

    void CaptureSourcePicker::cancel() {
        if(hwnd_ && IsWindow(hwnd_))
            PostMessageW(hwnd_, WM_CLOSE, 0, 0);
    }

    void CaptureSourcePicker::on_accept() {
        if(!hwnd_ || !listbox_)
            return;

        const LRESULT selected = SendMessageW(listbox_, LB_GETCURSEL, 0, 0);
        if(selected == LB_ERR)
            return;

        const LRESULT item_index = SendMessageW(listbox_, LB_GETITEMDATA, (WPARAM)selected, 0);
        if(item_index == LB_ERR || (size_t)item_index >= items_.size())
            return;

        const CaptureSourceItem &item = items_[(size_t)item_index];
        selection_ = CaptureSourceSelection{item.target, item_label(item)};
        DestroyWindow(hwnd_);
    }

    void CaptureSourcePicker::select_current() {
        on_accept();
    }

    bool CaptureSourcePicker::is_open() const {
        return hwnd_ && IsWindow(hwnd_);
    }

    bool CaptureSourcePicker::pump_once() {
        MSG msg;
        bool processed = false;
        while(PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            processed = true;
            if(msg.message == WM_QUIT)
                return false;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        (void)processed;
        return is_open();
    }

    std::optional<CaptureSourceSelection> CaptureSourcePicker::run() {
        if(!hwnd_)
            return std::nullopt;

        while(is_open()) {
            MSG msg;
            const BOOL result = GetMessageW(&msg, nullptr, 0, 0);
            if(result <= 0)
                break;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return selection_;
    }

    LRESULT CALLBACK CaptureSourcePicker::WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
        CaptureSourcePicker *self = reinterpret_cast<CaptureSourcePicker *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

        switch(msg) {
            case WM_CREATE: {
                CREATESTRUCTW *create = reinterpret_cast<CREATESTRUCTW *>(lparam);
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)create->lpCreateParams);
                return 0;
            }
            case WM_SIZE:
                if(self)
                    self->layout_children();
                return 0;
            case WM_COMMAND: {
                const int control_id = LOWORD(wparam);
                const int notification = HIWORD(wparam);
                if(control_id == ID_LISTBOX && notification == LBN_DBLCLK) {
                    if(self)
                        self->on_accept();
                    return 0;
                }
                if(control_id == ID_REFRESH) {
                    if(self)
                        self->refresh();
                    return 0;
                }
                if(control_id == ID_SELECT || control_id == IDOK) {
                    if(self)
                        self->on_accept();
                    return 0;
                }
                if(control_id == ID_CANCEL || control_id == IDCANCEL) {
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                    return 0;
                }
                break;
            }
            case WM_KEYDOWN:
                if(wparam == VK_ESCAPE) {
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                    return 0;
                }
                if(wparam == VK_RETURN) {
                    if(self)
                        self->on_accept();
                    return 0;
                }
                break;
            case WM_CLOSE:
                DestroyWindow(hwnd);
                return 0;
            case WM_DESTROY:
                if(self) {
                    self->hwnd_ = nullptr;
                    self->listbox_ = nullptr;
                    self->refresh_button_ = nullptr;
                    self->select_button_ = nullptr;
                    self->cancel_button_ = nullptr;
                }
                return 0;
        }

        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }

    std::optional<CaptureSourceSelection> show_capture_source_picker(HWND owner) {
        CaptureSourcePicker picker;
        if(!picker.create(owner, {}, true))
            return std::nullopt;
        picker.show();
        return picker.run();
    }
}

#endif // _WIN32
