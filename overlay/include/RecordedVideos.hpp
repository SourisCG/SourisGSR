#pragma once

#include <optional>
#include <stdint.h>
#include <string>
#include <vector>
#include <time.h>

namespace gsr {
    enum class RecordedVideoType {
        REPLAY,
        REGULAR,
        STREAM,
        EDIT
    };

    struct RecordedVideo {
        RecordedVideoType type = RecordedVideoType::REGULAR;
        time_t timestamp = 0;
        std::string filepath;
        std::optional<double> duration_seconds;
        std::string game_title;
        int64_t file_size = -1;
    };

    struct RecordedGame {
        std::string title;
        RecordedVideo newest_video;
        int num_videos = 0;
    };

    const char* recorded_video_type_to_string(RecordedVideoType type);
    std::string get_recorded_video_cache_name(const std::string &filepath);

    void add_recorded_video(RecordedVideoType type, const std::string &filepath, const std::string &game_title, const std::string &metadata_program_path);
    std::vector<RecordedVideo> get_existing_recorded_videos_newest_first();
    std::vector<RecordedGame> get_recorded_games_newest_first(const std::vector<RecordedVideo> &videos_newest_first);
    bool delete_recorded_video(const std::string &filepath);
    uint64_t get_recorded_videos_change_counter();
}
