#ifdef _WIN32

#include "../../include/CursorTracker/CursorTrackerWin.hpp"
#include "../../include/Win32Compat.hpp"

#include <string>

namespace gsr {
    void CursorTrackerWin::update() {
        POINT cursor_position{};
        if(!GetCursorPos(&cursor_position))
            return;

        MONITORINFOEXW monitor_info{};
        monitor_info.cbSize = sizeof(monitor_info);
        const HMONITOR monitor = MonitorFromPoint(cursor_position, MONITOR_DEFAULTTONEAREST);
        if(!monitor || !GetMonitorInfoW(monitor, &monitor_info))
            return;

        const int utf8_size = WideCharToMultiByte(CP_UTF8, 0, monitor_info.szDevice, -1, nullptr, 0, nullptr, nullptr);
        std::string monitor_name;
        if(utf8_size > 1) {
            monitor_name.resize((size_t)utf8_size - 1);
            WideCharToMultiByte(CP_UTF8, 0, monitor_info.szDevice, -1, monitor_name.data(), utf8_size, nullptr, nullptr);
        }

        cursor_info = CursorInfo{
            mgl::vec2i{cursor_position.x, cursor_position.y},
            std::move(monitor_name)
        };
    }

    std::optional<CursorInfo> CursorTrackerWin::get_latest_cursor_info() {
        return cursor_info;
    }
}

#endif
