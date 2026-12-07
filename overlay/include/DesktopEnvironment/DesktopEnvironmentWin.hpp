#pragma once

#ifdef _WIN32

#include "DesktopEnvironment.hpp"

namespace gsr {
    class DesktopEnvironmentWin : public DesktopEnvironment {
    public:
        DesktopEnvironmentWin() = default;
        DesktopEnvironmentWin(const DesktopEnvironmentWin&) = delete;
        DesktopEnvironmentWin& operator=(const DesktopEnvironmentWin&) = delete;
        ~DesktopEnvironmentWin() override = default;

        bool start() override;
        void update() override;
        FocusedWindow get_focused_window() override;
    };
}

#endif
