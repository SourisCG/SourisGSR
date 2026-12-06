#pragma once

#ifdef _WIN32

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "GlobalHotkeys/GlobalHotkeysWin.hpp"
#include "NotificationPopup.hpp"
#include "TrayIcon.hpp"
#include "souris/OverlayBackend.hpp"

#include <atomic>
#include <memory>
#include <string>

namespace gsr {

enum class WinRecordingState {
    IDLE,
    RECORDING,
    REPLAY_ACTIVE
};

/**
 * @brief Windows 11 ShadowPlay-style overlay and HUD controller.
 *
 * Anti-cheat-safe by construction:
 * - Zero DLL injection, zero Present/D3D11 hooks, zero WH_KEYBOARD_LL/WH_MOUSE_LL hooks.
 * - Zero SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE).
 * - Main overlay window is hidden with ShowWindow(hwnd, SW_HIDE) whenever closed,
 *   never leaving a persistent fullscreen WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT
 *   window active over games.
 * - Notifications use compact WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST
 *   toast windows via NotificationPopupWin.
 * - Global hotkeys use Win32 RegisterHotKey exclusively.
 */
class OverlayWin {
public:
    OverlayWin();
    OverlayWin(const OverlayWin &) = delete;
    OverlayWin &operator=(const OverlayWin &) = delete;
    ~OverlayWin();

    bool init();
    void shutdown();

    void show();
    void hide();
    void toggle_show();
    bool is_visible() const { return visible_; }

    void toggle_record();
    void toggle_replay();
    void save_replay();
    void take_screenshot();
    void request_quit();

    bool should_quit() const { return quit_requested_.load(); }
    void poll_events();
    void update();

    void show_toast(const std::string &title, const std::string &message, mgl::Color accent = mgl::Color(0, 210, 106, 255));
    HWND get_hwnd() const { return hwnd_; }

private:
    struct CardRect {
        int x, y, w, h;
        bool contains(int px, int py) const {
            return px >= x && px < (x + w) && py >= y && py < (y + h);
        }
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    void register_default_hotkeys();
    void render_hud();
    void handle_click(int x, int y);
    bool launch_recorder_command(const std::wstring &args);
    bool run_cli_ipc_command(const std::wstring &ipc_args, DWORD timeout_ms = 5000);
    void stop_active_process();
    std::wstring find_recorder_executable() const;
    std::wstring find_cli_executable() const;
    std::wstring get_ipc_socket_path() const;
    std::wstring get_videos_dir() const;
    std::wstring get_pictures_dir() const;

    HWND hwnd_ = NULL;
    bool class_registered_ = false;
    bool visible_ = false;
    std::atomic<bool> quit_requested_{false};
    WinRecordingState state_ = WinRecordingState::IDLE;

    HANDLE child_process_ = NULL;
    DWORD child_pid_ = 0;
    std::wstring ipc_socket_path_;
    ULONG_PTR gdiplus_token_ = 0;
    bool gdiplus_ok_ = false;

    int hover_index_ = -1;
    CardRect cards_[4]{};

    GlobalHotkeysWin hotkeys_;
    TrayIcon tray_;
    NotificationPopup popup_;
};

} // namespace gsr

#endif // _WIN32
