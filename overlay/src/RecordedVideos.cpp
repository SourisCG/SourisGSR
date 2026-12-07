#include "../include/RecordedVideos.hpp"
#include "../include/VideoMetadata.hpp"
#include "../include/VideoEditState.hpp"
#include "../include/VideoThumbnails.hpp"
#include "../include/Sha256.hpp"
#include "../include/Utils.hpp"
#include "../external/picojson.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <errno.h>
#include <fcntl.h>
#include <mutex>
#include <stdio.h>
#include <string.h>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#ifdef _WIN32
#include "../include/Win32Compat.hpp"
#include "../include/WinPath.hpp"
#else
#include <unistd.h>
#endif

namespace gsr {
    static std::atomic<uint64_t> recorded_videos_change_counter = 0;
    static std::mutex recorded_videos_file_mutex;

    // Cache keys and duplicate detection use the full path, not just the
    // filename. On Windows paths are normalised (separators/dots) and case
    // folded because the filesystem is case insensitive.
    static std::string recorded_video_path_key(const std::string &filepath) {
#ifdef _WIN32
        return winpath::casefold(winpath::normalize(filepath));
#else
        return filepath;
#endif
    }

    static bool recorded_video_paths_equal(const std::string &a, const std::string &b) {
#ifdef _WIN32
        return winpath::equals_ignore_case(winpath::normalize(a), winpath::normalize(b));
#else
        return a == b;
#endif
    }

    static std::string get_recorded_videos_filepath() {
        return get_state_dir() + "/recorded_videos.json";
    }

    static bool write_all(int fd, const std::string &data) {
        size_t written = 0;
        while(written < data.size()) {
            const ssize_t result = write(fd, data.data() + written, data.size() - written);
            if(result < 0) {
                if(errno == EINTR)
                    continue;
                return false;
            }
            written += (size_t)result;
        }
        return true;
    }

    std::string get_recorded_video_cache_name(const std::string &filepath) {
        return sha256_hex(recorded_video_path_key(filepath));
    }

    const char* recorded_video_type_to_string(RecordedVideoType type) {
        switch(type) {
            case RecordedVideoType::REPLAY:  return "replay";
            case RecordedVideoType::REGULAR: return "regular";
            case RecordedVideoType::STREAM:  return "stream";
            case RecordedVideoType::EDIT:    return "edit";
        }
        return "regular";
    }

    static bool parse_recorded_video_type(std::string_view str, RecordedVideoType &type) {
        for(RecordedVideoType candidate : {RecordedVideoType::REPLAY, RecordedVideoType::REGULAR, RecordedVideoType::STREAM, RecordedVideoType::EDIT}) {
            if(str == recorded_video_type_to_string(candidate)) {
                type = candidate;
                return true;
            }
        }
        return false;
    }

    static std::string recorded_video_to_json_line(const RecordedVideo &video) {
        picojson::object json;
        json["type"] = picojson::value(recorded_video_type_to_string(video.type));
        json["timestamp"] = picojson::value((double)video.timestamp);
        json["filepath"] = picojson::value(video.filepath);
        if(video.duration_seconds)
            json["duration"] = picojson::value(*video.duration_seconds);
        if(!video.game_title.empty())
            json["game_title"] = picojson::value(video.game_title);
        return picojson::value(std::move(json)).serialize() + "\n";
    }

    static bool json_to_non_negative_number(const picojson::value &json, double &number) {
        if(!json.is<double>() || !std::isfinite(json.get<double>()) || json.get<double>() < 0.0)
            return false;

        number = json.get<double>();
        return true;
    }

    static bool parse_recorded_video_line(std::string_view line, RecordedVideo &video) {
        picojson::value json;
        std::string error;
        picojson::parse(json, line.data(), line.data() + line.size(), &error);
        if(!error.empty() || !json.is<picojson::object>())
            return false;

        const picojson::value &type = json.get("type");
        const picojson::value &filepath = json.get("filepath");
        double timestamp = 0.0;
        if(!type.is<std::string>() || !parse_recorded_video_type(type.get<std::string>(), video.type))
            return false;
        if(!json_to_non_negative_number(json.get("timestamp"), timestamp) || !filepath.is<std::string>() || filepath.get<std::string>().empty())
            return false;

        video.timestamp = (time_t)timestamp;
        video.filepath = filepath.get<std::string>();

        double duration_seconds = 0.0;
        if(json_to_non_negative_number(json.get("duration"), duration_seconds))
            video.duration_seconds = duration_seconds;

        const picojson::value &game_title = json.get("game_title");
        if(game_title.is<std::string>())
            video.game_title = game_title.get<std::string>();
        return true;
    }

    static bool append_recorded_video(const RecordedVideo &video) {
        std::string state_dir = get_state_dir();
        if(create_directory_recursive(state_dir.data()) != 0) {
            fprintf(stderr, "gsr-ui error: failed to create directory %s, error: %s\n", state_dir.c_str(), strerror(errno));
            return false;
        }

        const std::string recorded_videos_filepath = get_recorded_videos_filepath();
        std::lock_guard<std::mutex> lock(recorded_videos_file_mutex);

        std::string existing_content;
        file_get_content(recorded_videos_filepath.c_str(), existing_content);
        existing_content += recorded_video_to_json_line(video);

        const bool written = file_overwrite(recorded_videos_filepath.c_str(), existing_content);
        if(!written)
            fprintf(stderr, "gsr-ui error: failed to write to %s\n", recorded_videos_filepath.c_str());
        return written;
    }

    void add_recorded_video(RecordedVideoType type, const std::string &filepath, const std::string &game_title, const std::string &metadata_program_path) {
        if(filepath.empty())
            return;

        RecordedVideo video;
        video.type = type;
        video.timestamp = time(nullptr);
        video.filepath = filepath;
        video.game_title = game_title;
        std::thread([metadata_program_path, video = std::move(video)]() mutable {
            video.duration_seconds = get_video_metadata(metadata_program_path, video.filepath).duration_seconds;
            if(append_recorded_video(video))
                ++recorded_videos_change_counter;
        }).detach();
    }

    static bool read_recorded_videos_file(std::string &content) {
        std::lock_guard<std::mutex> lock(recorded_videos_file_mutex);
        return file_get_content(get_recorded_videos_filepath().c_str(), content);
    }

    std::vector<RecordedVideo> get_existing_recorded_videos_newest_first() {
        std::vector<RecordedVideo> videos;
        std::string content;
        if(!read_recorded_videos_file(content))
            return videos;

        string_split_char(content, '\n', [&videos](std::string_view line) {
            RecordedVideo video;
            if(!parse_recorded_video_line(line, video))
                return true;

            video.file_size = get_regular_file_size(video.filepath.c_str());
            if(video.file_size >= 0)
                videos.push_back(std::move(video));
            return true;
        });

        std::reverse(videos.begin(), videos.end());
        std::stable_sort(videos.begin(), videos.end(), [](const RecordedVideo &a, const RecordedVideo &b) {
            return a.timestamp > b.timestamp;
        });

        std::unordered_set<std::string> seen_filepaths;
        videos.erase(std::remove_if(videos.begin(), videos.end(), [&seen_filepaths](const RecordedVideo &video) {
            return !seen_filepaths.insert(recorded_video_path_key(video.filepath)).second;
        }), videos.end());
        return videos;
    }

    std::vector<RecordedGame> get_recorded_games_newest_first(const std::vector<RecordedVideo> &videos_newest_first) {
        std::vector<RecordedGame> games;
        std::unordered_map<std::string, size_t> game_index_by_title;
        for(const RecordedVideo &video : videos_newest_first) {
            if(video.game_title.empty())
                continue;

            const auto [it, inserted] = game_index_by_title.try_emplace(video.game_title, games.size());
            if(inserted)
                games.push_back({video.game_title, video, 0});
            ++games[it->second].num_videos;
        }
        return games;
    }

    static void remove_recorded_video_entries(const std::string &filepath) {
        const std::string recorded_videos_filepath = get_recorded_videos_filepath();
        std::lock_guard<std::mutex> lock(recorded_videos_file_mutex);
        std::string content;
        if(!file_get_content(recorded_videos_filepath.c_str(), content))
            return;

        std::string new_content;
        string_split_char(content, '\n', [&filepath, &new_content](std::string_view line) {
            RecordedVideo video;
            const bool is_deleted_video = parse_recorded_video_line(line, video) && recorded_video_paths_equal(video.filepath, filepath);
            if(!line.empty() && !is_deleted_video) {
                new_content += line;
                new_content += '\n';
            }
            return true;
        });

        const std::string temp_filepath = recorded_videos_filepath + ".tmp";
        if(!file_overwrite(temp_filepath.c_str(), new_content) || !file_rename(temp_filepath.c_str(), recorded_videos_filepath.c_str()))
            fprintf(stderr, "gsr-ui error: failed to write %s\n", recorded_videos_filepath.c_str());
    }

    static bool has_recorded_video_with_path(const std::string &filepath) {
        const std::vector<RecordedVideo> videos = get_existing_recorded_videos_newest_first();
        return std::any_of(videos.begin(), videos.end(), [&filepath](const RecordedVideo &video) {
            return recorded_video_paths_equal(video.filepath, filepath);
        });
    }

    bool delete_recorded_video(const std::string &filepath) {
        if(!file_remove(filepath.c_str())) {
            fprintf(stderr, "gsr-ui error: failed to delete %s\n", filepath.c_str());
            return false;
        }

        remove_recorded_video_entries(filepath);
        ++recorded_videos_change_counter;

        // The cache key is derived from the full path, so only clear this
        // video's cache if no entry still references the same path.
        if(!has_recorded_video_with_path(filepath)) {
            remove_video_thumbnail(filepath);
            remove_video_edit_state(filepath);
        }
        return true;
    }

    uint64_t get_recorded_videos_change_counter() {
        return recorded_videos_change_counter;
    }
}
