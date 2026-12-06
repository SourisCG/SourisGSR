#pragma once

#include "VideoSection.hpp"

#include <stdint.h>
#include <string>
#include <vector>

namespace gsr {
    struct FileSizeSetting {
        bool enabled = false;
        double target_mib = 10.0;
    };

    struct ResolutionSetting {
        bool enabled = false;
        int32_t width = 1280;
        int32_t height = 720;
    };

    struct VideoEncodingSettings {
        bool enabled = false;
        std::string video_codec = "source";
        std::string audio_codec = "source";
        std::string container = "source";
        FileSizeSetting file_size;
        ResolutionSetting resolution;
        bool tonemap = false;
        bool yuv420 = false;
    };

    struct VideoEditState {
        std::vector<VideoSection> sections;
        double position_seconds = 0.0;
        std::vector<bool> audio_tracks;
        std::vector<double> audio_track_volumes;
        bool merge_audio_tracks = false;
        VideoEncodingSettings encoding;
    };

    VideoEditState load_video_edit_state(const std::string &video_filepath);
    void save_video_edit_state(const std::string &video_filepath, const VideoEditState &state);
    void remove_video_edit_state(const std::string &video_filepath);
}
