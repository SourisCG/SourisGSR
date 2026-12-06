#pragma once

#include <vector>

namespace gsr {
    struct VideoSection {
        double start_seconds = 0.0;
        double end_seconds = 0.0;
    };

    inline double get_sections_duration_seconds(const std::vector<VideoSection> &sections) {
        double duration_seconds = 0.0;
        for(const VideoSection &section : sections) {
            duration_seconds += section.end_seconds - section.start_seconds;
        }
        return duration_seconds;
    }
}
