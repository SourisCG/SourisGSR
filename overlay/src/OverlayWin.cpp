#ifdef _WIN32

#include "../include/OverlayWin.hpp"

#include <ole2.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shlobj.h>
#include <windowsx.h>

#ifdef SOURIS_HAS_ANGLE
#include <EGL/egl.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>

namespace gsr {

namespace {

constexpr const wchar_t *OVERLAY_WND_CLASS = L"SourisGSR_ShadowPlayOverlayClass";
constexpr int HUD_WIDTH = 720;
constexpr int HUD_HEIGHT = 210;

void add_rounded_rect(Gdiplus::GraphicsPath &path, float x, float y, float w, float h, float r) {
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

std::wstring find_executable_by_name(const wchar_t *exe_name) {
    wchar_t exe_path[MAX_PATH]{};
    GetModuleFileNameW(NULL, exe_path, MAX_PATH);
    std::filesystem::path dir = std::filesystem::path(exe_path).parent_path();

    const std::filesystem::path candidates[] = {
        dir / exe_name,
        std::filesystem::path(exe_name)
    };
    for (const auto &c : candidates) {
        std::error_code ec;
        if (std::filesystem::exists(c, ec) && std::filesystem::is_regular_file(c, ec))
            return c.wstring();
    }

    wchar_t found_path[MAX_PATH]{};
    const DWORD len = SearchPathW(nullptr, exe_name, nullptr, MAX_PATH, found_path, nullptr);
    if (len > 0 && len < MAX_PATH)
        return std::wstring(found_path, len);

    return L"";
}

} // namespace

OverlayWin::OverlayWin()
    : popup_(nullptr) {
    // Define 4 ShadowPlay action cards inside the HUD
    const int card_w = 156;
    const int card_h = 110;
    const int gap = 16;
    const int start_x = 24;
    const int start_y = 74;
    for (int i = 0; i < 4; ++i) {
        cards_[i] = CardRect{start_x + i * (card_w + gap), start_y, card_w, card_h};
    }
}

OverlayWin::~OverlayWin() {
    shutdown();
}

LRESULT CALLBACK OverlayWin::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW *cs = reinterpret_cast<CREATESTRUCTW *>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }

    OverlayWin *self = reinterpret_cast<OverlayWin *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self)
        return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_MOUSEMOVE: {
            const int mx = GET_X_LPARAM(lParam);
            const int my = GET_Y_LPARAM(lParam);
            int next_hover = -1;
            for (int i = 0; i < 4; ++i) {
                if (self->cards_[i].contains(mx, my)) {
                    next_hover = i;
                    break;
                }
            }
            if (next_hover != self->hover_index_) {
                self->hover_index_ = next_hover;
                self->render_hud();
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            const int mx = GET_X_LPARAM(lParam);
            const int my = GET_Y_LPARAM(lParam);
            self->handle_click(mx, my);
            return 0;
        }
        case WM_KEYDOWN: {
            if (wParam == VK_ESCAPE) {
                self->hide();
                return 0;
            }
            break;
        }
        case WM_CLOSE: {
            self->hide();
            return 0;
        }
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool OverlayWin::init() {
    Gdiplus::GdiplusStartupInput input;
    gdiplus_ok_ = (Gdiplus::GdiplusStartup(&gdiplus_token_, &input, nullptr) == Gdiplus::Ok);

    HINSTANCE hInstance = GetModuleHandleW(NULL);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.lpfnWndProc = OverlayWin::WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(NULL, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    wc.lpszClassName = OVERLAY_WND_CLASS;
    if (RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        class_registered_ = true;
    }

    RECT work_area{0, 0, 1920, 1080};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work_area, 0);
    const int pos_x = work_area.left + ((work_area.right - work_area.left) - HUD_WIDTH) / 2;
    const int pos_y = work_area.top + 36;

    // Anti-cheat-safe ShadowPlay HUD:
    // - Created hidden, shown ONLY when user opens overlay (Alt+Z), and hidden via ShowWindow(hwnd, SW_HIDE) on close.
    // - Never leaves a persistent fullscreen WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT window over games.
    // - Zero SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE).
    hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
        OVERLAY_WND_CLASS,
        L"SourisGSR ShadowPlay Overlay",
        WS_POPUP,
        pos_x, pos_y, HUD_WIDTH, HUD_HEIGHT,
        NULL,
        NULL,
        hInstance,
        this
    );

    if (!hwnd_)
        return false;

    ShowWindow(hwnd_, SW_HIDE);
    visible_ = false;

    register_default_hotkeys();

    tray_.set_command_callback([this](const std::string &cmd) {
        if (cmd == "toggle-show") toggle_show();
        else if (cmd == "toggle-record") toggle_record();
        else if (cmd == "toggle-replay") toggle_replay();
        else if (cmd == "replay-save") save_replay();
        else if (cmd == "quit") request_quit();
    });
    tray_.start();

    return true;
}

void OverlayWin::shutdown() {
    hotkeys_.unbind_all_keys();
    tray_.stop();
    popup_.hide();
    stop_active_process();

    if (hwnd_) {
        ShowWindow(hwnd_, SW_HIDE);
        DestroyWindow(hwnd_);
        hwnd_ = NULL;
    }
    if (class_registered_) {
        UnregisterClassW(OVERLAY_WND_CLASS, GetModuleHandleW(NULL));
        class_registered_ = false;
    }
    if (gdiplus_ok_) {
        Gdiplus::GdiplusShutdown(gdiplus_token_);
        gdiplus_token_ = 0;
        gdiplus_ok_ = false;
    }
    visible_ = false;
}

void OverlayWin::register_default_hotkeys() {
    // Exclusively Win32 RegisterHotKey — zero WH_KEYBOARD_LL / WH_MOUSE_LL hooks.
    hotkeys_.bind_key_press(Hotkey{'z', HOTKEY_MOD_LALT}, "toggle-show", [this](const std::string &) {
        toggle_show();
    });
    hotkeys_.bind_key_press(Hotkey{0xffc6, HOTKEY_MOD_LALT}, "toggle-record", [this](const std::string &) {
        toggle_record();
    });
    hotkeys_.bind_key_press(Hotkey{0xffc7, HOTKEY_MOD_LALT}, "replay-save", [this](const std::string &) {
        save_replay();
    });
    hotkeys_.bind_key_press(Hotkey{0xffc7, HOTKEY_MOD_LALT | HOTKEY_MOD_LSHIFT}, "toggle-replay", [this](const std::string &) {
        toggle_replay();
    });
    hotkeys_.bind_key_press(Hotkey{0xffc9, HOTKEY_MOD_LALT}, "take-screenshot", [this](const std::string &) {
        take_screenshot();
    });
}

void OverlayWin::show() {
    if (!hwnd_)
        return;
    visible_ = true;
    render_hud();
    ShowWindow(hwnd_, SW_SHOW);
    SetForegroundWindow(hwnd_);
}

void OverlayWin::hide() {
    visible_ = false;
    hover_index_ = -1;
    if (hwnd_ && IsWindow(hwnd_)) {
        ShowWindow(hwnd_, SW_HIDE);
    }
}

void OverlayWin::toggle_show() {
    if (visible_)
        hide();
    else
        show();
}

void OverlayWin::show_toast(const std::string &title, const std::string &message, mgl::Color accent) {
    NotificationPopupOptions opts;
    opts.title = title;
    opts.message = message;
    opts.accent_color = accent;
    opts.timeout_seconds = 4.0;
    opts.rounded_corners = true;
    popup_.show(opts);
}

void OverlayWin::toggle_record() {
    if (state_ == WinRecordingState::RECORDING) {
        stop_active_process();
        state_ = WinRecordingState::IDLE;
        show_toast("SourisGSR", "Recording stopped", mgl::Color(255, 180, 0, 255));
    } else {
        stop_active_process();
        if (find_recorder_executable().empty()) {
            show_toast("SourisGSR", "sgsr.exe not found", mgl::Color(235, 64, 52, 255));
            return;
        }
        ipc_socket_path_ = get_ipc_socket_path();
        std::error_code ec;
        std::filesystem::remove(ipc_socket_path_, ec);

        const std::wstring out_dir = get_videos_dir();
        const std::wstring args =
            L"-w screen -f 60 -c mp4 -o \"" + out_dir + L"\" -ipc \"" + ipc_socket_path_ + L"\"";
        if (launch_recorder_command(args)) {
            state_ = WinRecordingState::RECORDING;
            show_toast("SourisGSR", "Recording started", mgl::Color(235, 64, 52, 255));
        } else {
            show_toast("SourisGSR", "Failed to start sgsr.exe", mgl::Color(235, 64, 52, 255));
        }
    }
    if (visible_)
        render_hud();
}

void OverlayWin::toggle_replay() {
    if (state_ == WinRecordingState::REPLAY_ACTIVE) {
        stop_active_process();
        state_ = WinRecordingState::IDLE;
        show_toast("SourisGSR", "Instant Replay disabled", mgl::Color(255, 180, 0, 255));
    } else {
        stop_active_process();
        if (find_recorder_executable().empty()) {
            show_toast("SourisGSR", "sgsr.exe not found", mgl::Color(235, 64, 52, 255));
            return;
        }
        ipc_socket_path_ = get_ipc_socket_path();
        std::error_code ec;
        std::filesystem::remove(ipc_socket_path_, ec);

        const std::wstring out_dir = get_videos_dir();
        const std::wstring args =
            L"-w screen -f 60 -r 300 -c mp4 -o \"" + out_dir + L"\" -ipc \"" + ipc_socket_path_ + L"\"";
        if (launch_recorder_command(args)) {
            state_ = WinRecordingState::REPLAY_ACTIVE;
            show_toast("SourisGSR", "Instant Replay active (5 min)", mgl::Color(0, 210, 106, 255));
        } else {
            show_toast("SourisGSR", "Failed to start Instant Replay", mgl::Color(235, 64, 52, 255));
        }
    }
    if (visible_)
        render_hud();
}

void OverlayWin::save_replay() {
    if (state_ != WinRecordingState::REPLAY_ACTIVE || !child_process_ ||
        WaitForSingleObject(child_process_, 0) == WAIT_OBJECT_0) {
        if (child_process_ && WaitForSingleObject(child_process_, 0) == WAIT_OBJECT_0) {
            CloseHandle(child_process_);
            child_process_ = NULL;
            child_pid_ = 0;
            state_ = WinRecordingState::IDLE;
            if (visible_)
                render_hud();
        }
        show_toast("SourisGSR", "Instant Replay is not active", mgl::Color(255, 180, 0, 255));
        return;
    }

    if (find_cli_executable().empty()) {
        show_toast("SourisGSR", "sgsr-cli.exe not found", mgl::Color(235, 64, 52, 255));
        return;
    }

    if (run_cli_ipc_command(L"save-replay", 5000)) {
        show_toast("SourisGSR", "Instant Replay saved", mgl::Color(0, 210, 106, 255));
    } else {
        show_toast("SourisGSR", "Failed to save Instant Replay", mgl::Color(235, 64, 52, 255));
    }
}

void OverlayWin::take_screenshot() {
    const std::wstring recorder_exe = find_recorder_executable();
    if (recorder_exe.empty()) {
        show_toast("SourisGSR", "sgsr.exe not found", mgl::Color(235, 64, 52, 255));
        return;
    }

    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t filename_buf[64]{};
    std::swprintf(
        filename_buf,
        sizeof(filename_buf) / sizeof(filename_buf[0]),
        L"Screenshot_%04u-%02u-%02u_%02u-%02u-%02u.png",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

    const std::filesystem::path screenshot_path =
        std::filesystem::path(get_pictures_dir()) / filename_buf;
    const std::wstring args =
        L"-w screen -s native -scaler auto -sharpen 20 -c png -o \"" + screenshot_path.wstring() + L"\"";
    std::wstring cmdline = L"\"" + recorder_exe + L"\" " + args;

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(
            nullptr,
            cmdline.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_NO_WINDOW,
            nullptr,
            nullptr,
            &si,
            &pi)) {
        show_toast("SourisGSR", "Failed to launch sgsr.exe for screenshot", mgl::Color(235, 64, 52, 255));
        return;
    }

    const DWORD wait_res = WaitForSingleObject(pi.hProcess, 5000);
    DWORD exit_code = 1;
    const bool ok = (wait_res == WAIT_OBJECT_0) && GetExitCodeProcess(pi.hProcess, &exit_code) && (exit_code == 0);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    if (ok) {
        show_toast("SourisGSR", "Screenshot captured", mgl::Color(70, 160, 255, 255));
    } else {
        show_toast("SourisGSR", "Failed to capture screenshot", mgl::Color(235, 64, 52, 255));
    }
}

void OverlayWin::request_quit() {
    quit_requested_.store(true);
    hide();
}

void OverlayWin::handle_click(int x, int y) {
    for (int i = 0; i < 4; ++i) {
        if (!cards_[i].contains(x, y))
            continue;
        switch (i) {
            case 0: toggle_replay(); break;
            case 1: toggle_record(); break;
            case 2: take_screenshot(); break;
            case 3: hide(); break;
            default: break;
        }
        break;
    }
}

void OverlayWin::poll_events() {
    hotkeys_.poll_events();
    tray_.poll_commands();

    MSG msg;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            quit_requested_.store(true);
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

void OverlayWin::update() {
    popup_.update();
}

std::wstring OverlayWin::find_recorder_executable() const {
    return find_executable_by_name(L"sgsr.exe");
}

std::wstring OverlayWin::find_cli_executable() const {
    return find_executable_by_name(L"sgsr-cli.exe");
}

std::wstring OverlayWin::get_ipc_socket_path() const {
    wchar_t temp_dir[MAX_PATH]{};
    const DWORD len = GetTempPathW(MAX_PATH, temp_dir);
    std::filesystem::path base = (len > 0 && len < MAX_PATH) ? std::filesystem::path(temp_dir) : std::filesystem::path(L".");
    return (base / (L"sgsr-" + std::to_wstring(GetCurrentProcessId()) + L".sock")).wstring();
}

std::wstring OverlayWin::get_videos_dir() const {
    PWSTR path = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Videos, 0, NULL, &path)) && path) {
        std::wstring result(path);
        CoTaskMemFree(path);
        return result;
    }
    return L".";
}

std::wstring OverlayWin::get_pictures_dir() const {
    PWSTR path = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, 0, NULL, &path)) && path) {
        std::wstring result(path);
        CoTaskMemFree(path);
        return result;
    }
    return get_videos_dir();
}

bool OverlayWin::launch_recorder_command(const std::wstring &args) {
    const std::wstring exe = find_recorder_executable();
    if (exe.empty())
        return false;

    std::wstring cmdline = L"\"" + exe + L"\" " + args;

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(
            nullptr,
            cmdline.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP,
            nullptr,
            nullptr,
            &si,
            &pi)) {
        return false;
    }

    CloseHandle(pi.hThread);
    child_process_ = pi.hProcess;
    child_pid_ = pi.dwProcessId;
    return true;
}

bool OverlayWin::run_cli_ipc_command(const std::wstring &ipc_args, DWORD timeout_ms) {
    if (ipc_socket_path_.empty())
        return false;

    const std::wstring cli_exe = find_cli_executable();
    if (cli_exe.empty())
        return false;

    std::wstring cmdline =
        L"\"" + cli_exe + L"\" -ipc \"" + ipc_socket_path_ + L"\" " + ipc_args;

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(
            nullptr,
            cmdline.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_NO_WINDOW,
            nullptr,
            nullptr,
            &si,
            &pi)) {
        return false;
    }

    const DWORD wait_res = WaitForSingleObject(pi.hProcess, timeout_ms);
    DWORD exit_code = 1;
    const bool ok = (wait_res == WAIT_OBJECT_0) && GetExitCodeProcess(pi.hProcess, &exit_code) && (exit_code == 0);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return ok;
}

void OverlayWin::stop_active_process() {
    if (child_process_) {
        bool exited = (WaitForSingleObject(child_process_, 0) == WAIT_OBJECT_0);

        // 1. Gracefully stop sgsr.exe via AF_UNIX IPC ("stop") so muxer trailers are flushed.
        if (!exited && !ipc_socket_path_.empty()) {
            if (run_cli_ipc_command(L"stop", 3000)) {
                exited = (WaitForSingleObject(child_process_, 3000) == WAIT_OBJECT_0);
            }
        }

        // 2. Fallback graceful signal via console Ctrl+Break for the child process group.
        if (!exited && child_pid_ != 0) {
            GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, child_pid_);
            exited = (WaitForSingleObject(child_process_, 3000) == WAIT_OBJECT_0);
        }

        // 3. Last-resort timeout fallback only if sgsr.exe did not exit cleanly.
        if (!exited) {
            TerminateProcess(child_process_, 0);
            WaitForSingleObject(child_process_, 1000);
        }

        CloseHandle(child_process_);
        child_process_ = NULL;
        child_pid_ = 0;
    }

    if (!ipc_socket_path_.empty()) {
        std::error_code ec;
        std::filesystem::remove(ipc_socket_path_, ec);
        ipc_socket_path_.clear();
    }
}

void OverlayWin::render_hud() {
    if (!hwnd_ || !gdiplus_ok_)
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
    bmi.bmiHeader.biWidth = HUD_WIDTH;
    bmi.bmiHeader.biHeight = -HUD_HEIGHT;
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

    std::memset(bits, 0, static_cast<size_t>(HUD_WIDTH) * HUD_HEIGHT * 4);
    HGDIOBJ old_bmp = SelectObject(mem_dc, dib);

    {
        Gdiplus::Graphics g(mem_dc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

        Gdiplus::GraphicsPath bg_path;
        add_rounded_rect(bg_path, 1.0f, 1.0f, static_cast<float>(HUD_WIDTH - 2), static_cast<float>(HUD_HEIGHT - 2), 16.0f);

        Gdiplus::SolidBrush bg_brush(Gdiplus::Color(240, 18, 20, 25));
        g.FillPath(&bg_brush, &bg_path);

        Gdiplus::Pen border_pen(Gdiplus::Color(90, 255, 255, 255), 1.0f);
        g.DrawPath(&border_pen, &bg_path);

        Gdiplus::FontFamily ff(L"Segoe UI");
        Gdiplus::Font header_font(&ff, 18.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font sub_font(&ff, 12.5f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font card_title_font(&ff, 14.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);

        Gdiplus::SolidBrush white_brush(Gdiplus::Color(255, 245, 247, 250));
        Gdiplus::SolidBrush muted_brush(Gdiplus::Color(200, 165, 175, 190));

        g.DrawString(L"SourisGSR  ShadowPlay", -1, &header_font, Gdiplus::PointF(24.0f, 20.0f), &white_brush);
        const wchar_t *status_str = L"Ready  |  Alt+Z Toggle  |  Alt+F9 Record  |  Alt+F10 Save Replay";
        if (state_ == WinRecordingState::RECORDING)
            status_str = L"RECORDING  |  Alt+F9 Stop";
        else if (state_ == WinRecordingState::REPLAY_ACTIVE)
            status_str = L"INSTANT REPLAY ON  |  Alt+F10 Save  |  Alt+Shift+F10 Stop";
        g.DrawString(status_str, -1, &sub_font, Gdiplus::PointF(24.0f, 46.0f), &muted_brush);

        const wchar_t *labels[4] = {
            (state_ == WinRecordingState::REPLAY_ACTIVE) ? L"Replay: ON" : L"Instant Replay",
            (state_ == WinRecordingState::RECORDING) ? L"Stop Record" : L"Record",
            L"Screenshot",
            L"Close (Esc)"
        };
        const wchar_t *hints[4] = {
            L"Alt+Shift+F10",
            L"Alt+F9",
            L"Alt+F12",
            L"Alt+Z"
        };
        const Gdiplus::Color accents[4] = {
            Gdiplus::Color(255, 0, 210, 106),
            Gdiplus::Color(255, 235, 64, 52),
            Gdiplus::Color(255, 70, 160, 255),
            Gdiplus::Color(255, 140, 150, 165)
        };

        Gdiplus::StringFormat center_fmt;
        center_fmt.SetAlignment(Gdiplus::StringAlignmentCenter);

        for (int i = 0; i < 4; ++i) {
            const CardRect &c = cards_[i];
            Gdiplus::GraphicsPath cp;
            add_rounded_rect(cp, static_cast<float>(c.x), static_cast<float>(c.y), static_cast<float>(c.w), static_cast<float>(c.h), 12.0f);

            const bool hovered = (hover_index_ == i);
            Gdiplus::SolidBrush cb(hovered ? Gdiplus::Color(255, 42, 47, 58) : Gdiplus::Color(255, 30, 34, 42));
            g.FillPath(&cb, &cp);

            Gdiplus::Pen cpen(hovered ? accents[i] : Gdiplus::Color(70, 255, 255, 255), hovered ? 1.8f : 1.0f);
            g.DrawPath(&cpen, &cp);

            // Top accent pill
            Gdiplus::SolidBrush ab(accents[i]);
            Gdiplus::GraphicsPath ap;
            add_rounded_rect(ap, static_cast<float>(c.x + 16), static_cast<float>(c.y + 14), static_cast<float>(c.w - 32), 4.0f, 2.0f);
            g.FillPath(&ab, &ap);

            g.DrawString(labels[i], -1, &card_title_font, Gdiplus::RectF(static_cast<float>(c.x + 8), static_cast<float>(c.y + 38), static_cast<float>(c.w - 16), 24.0f), &center_fmt, &white_brush);
            g.DrawString(hints[i], -1, &sub_font, Gdiplus::RectF(static_cast<float>(c.x + 8), static_cast<float>(c.y + 68), static_cast<float>(c.w - 16), 20.0f), &center_fmt, &muted_brush);
        }
    }

    RECT wnd_rect{};
    GetWindowRect(hwnd_, &wnd_rect);
    POINT dst_pos{wnd_rect.left, wnd_rect.top};
    SIZE wnd_size{HUD_WIDTH, HUD_HEIGHT};
    POINT src_pos{0, 0};
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.BlendFlags = 0;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;

    UpdateLayeredWindow(hwnd_, screen_dc, &dst_pos, &wnd_size, mem_dc, &src_pos, 0, &blend, ULW_ALPHA);

    SelectObject(mem_dc, old_bmp);
    DeleteObject(dib);
    DeleteDC(mem_dc);
    ReleaseDC(NULL, screen_dc);
}

} // namespace gsr

#ifdef SOURIS_OVERLAY_WIN_MAIN
int main(int argc, char **argv) {
    bool launch_show = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "launch-show") == 0) {
            launch_show = true;
        }
    }

#ifdef SOURIS_HAS_ANGLE
    // Probe ANGLE EGL availability cleanly (optional hardware-accelerated path)
    EGLDisplay egl_dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (egl_dpy != EGL_NO_DISPLAY) {
        eglInitialize(egl_dpy, nullptr, nullptr);
        eglTerminate(egl_dpy);
    }
#endif

    gsr::OverlayWin overlay;
    if (!overlay.init()) {
        fprintf(stderr, "Error: failed to initialize Windows ShadowPlay overlay\n");
        return 1;
    }

    if (launch_show) {
        overlay.show();
    } else {
        overlay.show_toast("SourisGSR", "Press Alt+Z to open ShadowPlay overlay");
    }

    while (!overlay.should_quit()) {
        overlay.poll_events();
        overlay.update();
        Sleep(overlay.is_visible() ? 16 : 50);
    }

    overlay.shutdown();
    return 0;
}
#endif // SOURIS_OVERLAY_WIN_MAIN

#endif // _WIN32
