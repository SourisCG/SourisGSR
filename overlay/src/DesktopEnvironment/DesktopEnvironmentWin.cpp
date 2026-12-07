#ifdef _WIN32

#include "../../include/DesktopEnvironment/DesktopEnvironmentWin.hpp"
#include "../../include/Win32Compat.hpp"

#include <string>

namespace gsr {
    bool DesktopEnvironmentWin::start() {
        return true;
    }

    void DesktopEnvironmentWin::update() {
    }

    FocusedWindow DesktopEnvironmentWin::get_focused_window() {
        FocusedWindow focused_window;

        const HWND hwnd = GetForegroundWindow();
        if(!hwnd)
            return focused_window;

        wchar_t title[1024]{};
        const int title_length = GetWindowTextW(hwnd, title, (int)(sizeof(title) / sizeof(title[0])));
        if(title_length > 0) {
            const int utf8_size = WideCharToMultiByte(CP_UTF8, 0, title, title_length, nullptr, 0, nullptr, nullptr);
            if(utf8_size > 0) {
                focused_window.title.resize((size_t)utf8_size);
                WideCharToMultiByte(CP_UTF8, 0, title, title_length, focused_window.title.data(), utf8_size, nullptr, nullptr);
            }
        }

        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        focused_window.pid = (pid_t)pid;
        return focused_window;
    }
}

#endif
