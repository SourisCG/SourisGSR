#include "../include/VideoEditState.hpp"
#include "../include/RecordedVideos.hpp"
#include "../include/Utils.hpp"
#include "../external/picojson.h"

#include <algorithm>
#include <cmath>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include "../include/Win32Compat.hpp"
#else
#include <unistd.h>
#endif

namespace gsr {
    static std::string get_video_edit_states_dir() {
        return get_state_dir() + "/edited";
    }

    static std::string get_video_edit_state_filepath(const std::string &video_filepath) {
        return get_video_edit_states_dir() + "/" + get_recorded_video_cache_name(video_filepath) + ".json";
    }

    static bool json_to_seconds(const picojson::value &json, double &seconds) {
        if(!json.is<double>())
            return false;

        seconds = json.get<double>();
        return std::isfinite(seconds) && seconds >= 0.0;
    }

    static bool json_to_section(const picojson::value &json, VideoSection &section) {
        return json.is<picojson::object>()
            && json_to_seconds(json.get("start"), section.start_seconds)
            && json_to_seconds(json.get("end"), section.end_seconds)
            && section.end_seconds > section.start_seconds;
    }

    static bool json_to_sections(const picojson::value &json, std::vector<VideoSection> &sections) {
        if(!json.is<picojson::array>())
            return false;

        double previous_end_seconds = 0.0;
        for(const picojson::value &section_json : json.get<picojson::array>()) {
            VideoSection section;
            if(!json_to_section(section_json, section) || section.start_seconds < previous_end_seconds)
                return false;

            previous_end_seconds = section.end_seconds;
            sections.push_back(section);
        }
        return true;
    }

    static std::vector<bool> json_to_audio_tracks(const picojson::value &json) {
        std::vector<bool> audio_tracks;
        if(!json.is<picojson::array>())
            return audio_tracks;

        for(const picojson::value &enabled : json.get<picojson::array>()) {
            audio_tracks.push_back(!enabled.is<bool>() || enabled.get<bool>());
        }
        return audio_tracks;
    }

    static std::vector<double> json_to_audio_track_volumes(const picojson::value &json) {
        std::vector<double> volumes;
        if(!json.is<picojson::array>())
            return volumes;

        for(const picojson::value &volume : json.get<picojson::array>()) {
            const bool valid = volume.is<double>() && std::isfinite(volume.get<double>());
            volumes.push_back(valid ? std::clamp(volume.get<double>(), 0.0, 1.0) : 1.0);
        }
        return volumes;
    }

    static const picojson::value& get_object_field(const picojson::value &json, const char *key) {
        static const picojson::value null_value;
        return json.is<picojson::object>() ? json.get(key) : null_value;
    }

    static bool json_to_bool(const picojson::value &json, const char *key, bool default_value) {
        const picojson::value &value = get_object_field(json, key);
        return value.is<bool>() ? value.get<bool>() : default_value;
    }

    static std::string json_to_string(const picojson::value &json, const char *key, const std::string &default_value) {
        const picojson::value &value = get_object_field(json, key);
        return value.is<std::string>() ? value.get<std::string>() : default_value;
    }

    static double json_to_positive_number(const picojson::value &json, const char *key, double default_value) {
        const picojson::value &value = get_object_field(json, key);
        if(!value.is<double>() || !(value.get<double>() > 0.0 && value.get<double>() <= 1e9))
            return default_value;
        return value.get<double>();
    }

    static int32_t json_to_positive_int(const picojson::value &json, const char *key, int32_t default_value) {
        const picojson::value &value = get_object_field(json, key);
        if(!value.is<double>() || !(value.get<double>() >= 1.0 && value.get<double>() <= 1e9))
            return default_value;
        return (int32_t)value.get<double>();
    }

    static VideoEncodingSettings json_to_encoding_settings(const picojson::value &json) {
        VideoEncodingSettings settings;
        if(!json.is<picojson::object>())
            return settings;

        settings.enabled = json_to_bool(json, "enabled", settings.enabled);
        settings.video_codec = json_to_string(json, "video_codec", settings.video_codec);
        settings.audio_codec = json_to_string(json, "audio_codec", settings.audio_codec);
        settings.container = json_to_string(json, "container", settings.container);

        const picojson::value &file_size = json.get("file_size");
        settings.file_size.enabled = json_to_bool(file_size, "enabled", settings.file_size.enabled);
        settings.file_size.target_mib = json_to_positive_number(file_size, "target_mib", settings.file_size.target_mib);

        const picojson::value &resolution = json.get("resolution");
        settings.resolution.enabled = json_to_bool(resolution, "enabled", settings.resolution.enabled);
        settings.resolution.width = json_to_positive_int(resolution, "width", settings.resolution.width);
        settings.resolution.height = json_to_positive_int(resolution, "height", settings.resolution.height);

        settings.tonemap = json_to_bool(json, "tonemap", settings.tonemap);
        settings.yuv420 = json_to_bool(json, "yuv420", settings.yuv420);
        return settings;
    }

    static picojson::value encoding_settings_to_json(const VideoEncodingSettings &settings) {
        picojson::object file_size;
        file_size["enabled"] = picojson::value(settings.file_size.enabled);
        file_size["target_mib"] = picojson::value(settings.file_size.target_mib);

        picojson::object resolution;
        resolution["enabled"] = picojson::value(settings.resolution.enabled);
        resolution["width"] = picojson::value((double)settings.resolution.width);
        resolution["height"] = picojson::value((double)settings.resolution.height);

        picojson::object json;
        json["enabled"] = picojson::value(settings.enabled);
        json["video_codec"] = picojson::value(settings.video_codec);
        json["audio_codec"] = picojson::value(settings.audio_codec);
        json["container"] = picojson::value(settings.container);
        json["file_size"] = picojson::value(std::move(file_size));
        json["resolution"] = picojson::value(std::move(resolution));
        json["tonemap"] = picojson::value(settings.tonemap);
        json["yuv420"] = picojson::value(settings.yuv420);
        return picojson::value(std::move(json));
    }

    static picojson::value section_to_json(const VideoSection &section) {
        picojson::object section_json;
        section_json["start"] = picojson::value(section.start_seconds);
        section_json["end"] = picojson::value(section.end_seconds);
        return picojson::value(std::move(section_json));
    }

    VideoEditState load_video_edit_state(const std::string &video_filepath) {
        VideoEditState state;
        std::string content;
        if(!file_get_content(get_video_edit_state_filepath(video_filepath).c_str(), content))
            return state;

        picojson::value json;
        if(!picojson::parse(json, content).empty() || !json.is<picojson::object>())
            return state;

        if(!json_to_sections(json.get("sections"), state.sections))
            state.sections.clear();

        if(!json_to_seconds(json.get("position"), state.position_seconds))
            state.position_seconds = 0.0;
        state.audio_tracks = json_to_audio_tracks(json.get("audio_tracks"));
        state.audio_track_volumes = json_to_audio_track_volumes(json.get("audio_track_volumes"));
        const picojson::value &merge_audio_tracks = json.get("merge_audio_tracks");
        state.merge_audio_tracks = merge_audio_tracks.is<bool>() && merge_audio_tracks.get<bool>();
        state.encoding = json_to_encoding_settings(json.get("encoding"));
        return state;
    }

    void save_video_edit_state(const std::string &video_filepath, const VideoEditState &state) {
        std::string states_dir = get_video_edit_states_dir();
        if(create_directory_recursive(states_dir.data()) != 0) {
            fprintf(stderr, "gsr-ui error: failed to create directory %s, error: %s\n", states_dir.c_str(), strerror(errno));
            return;
        }

        picojson::array sections_json;
        sections_json.reserve(state.sections.size());
        for(const VideoSection &section : state.sections) {
            sections_json.push_back(section_to_json(section));
        }

        picojson::object root_json;
        root_json["sections"] = picojson::value(std::move(sections_json));
        root_json["position"] = picojson::value(state.position_seconds);

        picojson::array audio_tracks_json;
        for(bool enabled : state.audio_tracks) {
            audio_tracks_json.push_back(picojson::value(enabled));
        }
        root_json["audio_tracks"] = picojson::value(std::move(audio_tracks_json));

        picojson::array audio_track_volumes_json;
        for(double volume : state.audio_track_volumes) {
            audio_track_volumes_json.push_back(picojson::value(volume));
        }
        root_json["audio_track_volumes"] = picojson::value(std::move(audio_track_volumes_json));
        root_json["merge_audio_tracks"] = picojson::value(state.merge_audio_tracks);
        root_json["encoding"] = encoding_settings_to_json(state.encoding);

        const std::string state_filepath = get_video_edit_state_filepath(video_filepath);
        if(!file_overwrite(state_filepath.c_str(), picojson::value(std::move(root_json)).serialize(true)))
            fprintf(stderr, "gsr-ui error: failed to write %s\n", state_filepath.c_str());
    }

    void remove_video_edit_state(const std::string &video_filepath) {
        file_remove(get_video_edit_state_filepath(video_filepath).c_str());
    }
}
