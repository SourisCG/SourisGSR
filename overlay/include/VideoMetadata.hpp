#pragma once

#include <optional>
#include <string>

namespace gsr {
    struct VideoMetadata {
        std::optional<double> duration_seconds;
    };

    VideoMetadata get_video_metadata(const std::string &metadata_program_path, const std::string &video_filepath);
}
