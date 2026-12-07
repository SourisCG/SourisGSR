#pragma once

#ifdef _WIN32

#include "CursorTracker.hpp"
#include <optional>

namespace gsr {
    class CursorTrackerWin : public CursorTracker {
    public:
        CursorTrackerWin() = default;
        CursorTrackerWin(const CursorTrackerWin&) = delete;
        CursorTrackerWin& operator=(const CursorTrackerWin&) = delete;
        ~CursorTrackerWin() override = default;

        void update() override;
        std::optional<CursorInfo> get_latest_cursor_info() override;
    private:
        std::optional<CursorInfo> cursor_info;
    };
}

#endif
