#pragma once

#include "../VideoPlayerProcess.hpp"

#include <functional>
#include <string>

namespace gsr {
    struct Config;
    struct GsrInfo;
    class VideoEditorJobs;

    struct VideoEditorContext {
        VideoPlayerContext video_player;
        std::string thumbnailer_program_path;
        Config *config = nullptr;
        const GsrInfo *gsr_info = nullptr;
        VideoEditorJobs *editor_jobs = nullptr;
        std::function<void()> hide_overlay;
        std::function<void(const char *message)> show_error;
    };
}
