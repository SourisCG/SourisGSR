#pragma once

#include "DesktopEnvironment.hpp"
#include <sys/types.h>

namespace gsr {
    class DesktopEnvironmentKde : public DesktopEnvironment {
    public:
        DesktopEnvironmentKde(std::string helper_program_path) : helper_program_path(std::move(helper_program_path)) {}
        DesktopEnvironmentKde(const DesktopEnvironmentKde&) = delete;
        DesktopEnvironmentKde& operator=(const DesktopEnvironmentKde&) = delete;
        ~DesktopEnvironmentKde();

        bool start() override;
        void update() override;
        FocusedWindow get_focused_window() override;
        //std::string get_focused_monitor_name() override;
    private:
        void shutdown();
    private:
        std::string helper_program_path;
        pid_t process_id = -1;
        FILE *stdout_file = nullptr;
        int read_fd = -1;
        char line_buffer[1024];
        std::string line;

        std::string window_title;
        std::string monitor_name;
        pid_t window_pid = -1;
    };
}