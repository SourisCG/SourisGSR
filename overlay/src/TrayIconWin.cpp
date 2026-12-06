#ifdef _WIN32

#include "../include/TrayIcon.hpp"
#include <windows.h>
#include <shellapi.h>

#include <chrono>
#include <cstring>
#include <cwchar>
#include <utility>

namespace gsr {

namespace {

constexpr UINT WM_TRAYICON = WM_USER + 100;
constexpr UINT TRAY_ICON_ID = 1;

constexpr UINT IDM_TRAY_SHOW = 1001;
constexpr UINT IDM_TRAY_RECORD = 1002;
constexpr UINT IDM_TRAY_REPLAY = 1003;
constexpr UINT IDM_TRAY_SAVE_REPLAY = 1004;
constexpr UINT IDM_TRAY_QUIT = 1005;

constexpr const wchar_t *TRAY_WND_CLASS = L"SourisGSR_TrayWindowClass";

} // namespace

static LRESULT CALLBACK TrayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if(msg == WM_NCCREATE) {
        CREATESTRUCTW *cs = reinterpret_cast<CREATESTRUCTW *>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }

    TrayIcon *self = reinterpret_cast<TrayIcon *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if(!self)
        return DefWindowProcW(hwnd, msg, wParam, lParam);

    if(msg == WM_TRAYICON) {
        const UINT event_id = LOWORD(lParam);
        if(event_id == WM_LBUTTONUP || event_id == NIN_SELECT) {
            self->enqueue_command("toggle-show");
            return 0;
        }
        if(event_id == WM_RBUTTONUP || event_id == WM_CONTEXTMENU) {
            POINT pt{};
            GetCursorPos(&pt);

            SetForegroundWindow(hwnd);
            HMENU menu = CreatePopupMenu();
            if(menu) {
                AppendMenuW(menu, MF_STRING, IDM_TRAY_SHOW, L"Mostrar");
                AppendMenuW(menu, MF_STRING, IDM_TRAY_RECORD, L"Grabar");
                AppendMenuW(menu, MF_STRING, IDM_TRAY_REPLAY, L"Replay");
                AppendMenuW(menu, MF_STRING, IDM_TRAY_SAVE_REPLAY, L"Guardar replay");
                AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
                AppendMenuW(menu, MF_STRING, IDM_TRAY_QUIT, L"Salir");

                const UINT cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, hwnd, NULL);
                DestroyMenu(menu);
                PostMessageW(hwnd, WM_NULL, 0, 0);

                if(cmd == IDM_TRAY_SHOW) self->enqueue_command("toggle-show");
                else if(cmd == IDM_TRAY_RECORD) self->enqueue_command("toggle-record");
                else if(cmd == IDM_TRAY_REPLAY) self->enqueue_command("toggle-replay");
                else if(cmd == IDM_TRAY_SAVE_REPLAY) self->enqueue_command("replay-save");
                else if(cmd == IDM_TRAY_QUIT) self->enqueue_command("quit");
            }
            return 0;
        }
        return 0;
    }

    if(msg == WM_CLOSE) {
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

TrayIcon::TrayIcon() = default;

TrayIcon::~TrayIcon() {
    stop();
}

bool TrayIcon::start() {
    if(started.exchange(true))
        return running.load();

    running.store(true);
    settled.store(false);
    worker = std::thread(&TrayIcon::thread_main, this);

    for(int i = 0; i < 50 && !settled.load(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));

    return running.load();
}

void TrayIcon::stop() {
    running.store(false);
    HWND hwnd = static_cast<HWND>(native_hwnd.load());
    if(hwnd)
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
    if(worker.joinable())
        worker.join();
    native_hwnd.store(nullptr);
    started.store(false);
    settled.store(false);
}

bool TrayIcon::is_running() const {
    return running.load();
}

void TrayIcon::set_command_callback(std::function<void(const std::string &)> cb) {
    std::lock_guard<std::mutex> lock(cmd_mutex);
    on_command = std::move(cb);
}

void TrayIcon::poll_commands() {
    std::queue<std::string> local;
    std::function<void(const std::string &)> cb;
    {
        std::lock_guard<std::mutex> lock(cmd_mutex);
        std::swap(local, pending_commands);
        cb = on_command;
    }
    while(!local.empty()) {
        if(cb)
            cb(local.front());
        local.pop();
    }
}

void TrayIcon::enqueue_command(const char *cmd) {
    if(!cmd)
        return;
    bool has_callback = false;
    {
        std::lock_guard<std::mutex> lock(cmd_mutex);
        pending_commands.emplace(cmd);
        has_callback = static_cast<bool>(on_command);
    }
    if(std::strcmp(cmd, "quit") == 0 && !has_callback) {
        HWND hwnd = static_cast<HWND>(native_hwnd.load());
        if(hwnd)
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
    }
}

void TrayIcon::thread_main() {
    HINSTANCE hInstance = GetModuleHandleW(NULL);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.lpfnWndProc = TrayWndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = TRAY_WND_CLASS;
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(
        0,
        TRAY_WND_CLASS,
        L"SourisGSR_Tray",
        WS_POPUP,
        0, 0, 0, 0,
        NULL,
        NULL,
        hInstance,
        this
    );
    if(!hwnd) {
        UnregisterClassW(TRAY_WND_CLASS, hInstance);
        running.store(false);
        settled.store(true);
        return;
    }
    native_hwnd.store(hwnd);

    HICON custom_icon = LoadIconW(hInstance, MAKEINTRESOURCEW(1));
    bool owns_icon = false;
    if(!custom_icon) {
        custom_icon = static_cast<HICON>(LoadImageW(
            NULL,
            L"images\\sourisgsr_logo.ico",
            IMAGE_ICON,
            0, 0,
            LR_LOADFROMFILE | LR_DEFAULTSIZE
        ));
        owns_icon = (custom_icon != NULL);
    }

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(NOTIFYICONDATAW);
    nid.hWnd = hwnd;
    nid.uID = TRAY_ICON_ID;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_TRAYICON;
    nid.hIcon = custom_icon ? custom_icon : LoadIconW(NULL, reinterpret_cast<LPCWSTR>(IDI_APPLICATION));
    nid.uVersion = NOTIFYICON_VERSION_4;
    wcsncpy_s(nid.szTip, L"SourisGSR", _TRUNCATE);

    if(!Shell_NotifyIconW(NIM_ADD, &nid)) {
        if(owns_icon && custom_icon)
            DestroyIcon(custom_icon);
        native_hwnd.store(nullptr);
        DestroyWindow(hwnd);
        UnregisterClassW(TRAY_WND_CLASS, hInstance);
        running.store(false);
        settled.store(true);
        return;
    }

    Shell_NotifyIconW(NIM_SETVERSION, &nid);
    settled.store(true);

    MSG msg;
    while(running.load() && GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    Shell_NotifyIconW(NIM_DELETE, &nid);
    if(owns_icon && custom_icon)
        DestroyIcon(custom_icon);
    native_hwnd.store(nullptr);
    DestroyWindow(hwnd);
    UnregisterClassW(TRAY_WND_CLASS, hInstance);
    running.store(false);
}

} // namespace gsr

#endif // _WIN32
