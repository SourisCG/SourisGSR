#ifdef _WIN32

#include "../include/TrayIcon.hpp"
#include <windows.h>
#include <shellapi.h>

namespace gsr {

#define WM_TRAYICON (WM_USER + 100)
#define TRAY_ICON_ID 1

static const wchar_t* TRAY_WND_CLASS = L"SourisGSR_TrayWindowClass";
static HWND g_tray_hwnd = NULL;
static NOTIFYICONDATAW g_nid;

static LRESULT CALLBACK TrayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_TRAYICON) {
        if (LOWORD(lParam) == WM_LBUTTONUP || LOWORD(lParam) == WM_RBUTTONUP) {
            // Click on tray icon: trigger overlay toggle
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

TrayIcon::TrayIcon() = default;

TrayIcon::~TrayIcon() {
    stop();
}

bool TrayIcon::start() {
    if (running.load())
        return true;

    WNDCLASSW wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = TrayWndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = TRAY_WND_CLASS;
    RegisterClassW(&wc);

    g_tray_hwnd = CreateWindowW(TRAY_WND_CLASS, L"SourisGSR_Tray", WS_POPUP, 0, 0, 0, 0, NULL, NULL, wc.hInstance, NULL);
    if (!g_tray_hwnd)
        return false;

    memset(&g_nid, 0, sizeof(g_nid));
    g_nid.cbSize = sizeof(NOTIFYICONDATAW);
    g_nid.hWnd = g_tray_hwnd;
    g_nid.uID = TRAY_ICON_ID;
    g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    wcscpy_s(g_nid.szTip, L"SourisGSR — NVIDIA ShadowPlay Overlay");

    if (!Shell_NotifyIconW(NIM_ADD, &g_nid)) {
        DestroyWindow(g_tray_hwnd);
        g_tray_hwnd = NULL;
        return false;
    }

    running.store(true);
    started.store(true);
    settled.store(true);
    return true;
}

void TrayIcon::stop() {
    if (!running.exchange(false))
        return;

    if (g_tray_hwnd) {
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        DestroyWindow(g_tray_hwnd);
        g_tray_hwnd = NULL;
    }
    UnregisterClassW(TRAY_WND_CLASS, GetModuleHandleW(NULL));
    started.store(false);
    settled.store(false);
}

bool TrayIcon::is_running() const {
    return running.load();
}

void TrayIcon::thread_main() {
    // Message loop handled by Win32 dispatcher
}

} // namespace gsr

#endif // _WIN32
