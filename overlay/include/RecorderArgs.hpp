#pragma once

#include "Config.hpp"

#include <string>
#include <vector>

namespace gsr {
    // Input for the recorder arguments shared by record/replay/stream. Kept
    // free of Overlay state so it can be unit tested without a window/GPU.
    struct CommonRecorderArgsInput {
        MainConfig main_config;
        RecordOptions record_options;
        std::vector<std::string> audio_tracks;
        std::string video_bitrate;
        // Video resolution, for example "1920x1080". Only emitted with -s when
        // the capture area is "focused" or change_video_resolution is true.
        std::string resolution;
        // Region passed to -region ("WxH+X+Y"), only used when
        // record_area_option == "region".
        std::string region_command;
        // Windows IPC socket path. Empty disables -ipc.
        std::string ipc_path;
        // False when the caller forced a window capture (record-window hotkey),
        // where restoring an old portal session would be wrong.
        bool allow_portal_restore = true;
    };

    // Returns the common "-q ... -a ... -scaler ... -sharpen ..." argument
    // list, without a trailing nullptr.
    std::vector<std::string> build_common_recorder_args(const CommonRecorderArgsInput &input);

    struct ReplayRecorderArgsInput {
        CommonRecorderArgsInput common;
        std::string capture_source;        // already composed "-w" value
        std::string container;             // -c
        std::string audio_codec;           // -ac
        std::string color_range;           // -cr
        std::string pixel_format;          // -pixfmt
        std::string framerate_mode;        // -fm
        std::string video_codec;           // -k
        std::string encoder = "gpu";       // -encoder
        int fps = 60;
        int replay_time = 60;
        bool record_cursor = true;
        bool restart_replay_on_save = false;
        std::string replay_storage;        // -replay-storage
        std::string output_directory;      // -o (replay files)
        std::string recording_output_directory; // -ro (record started from replay)
    };

    // Full argument list used to launch sgsr for Instant Replay. Excludes the
    // trailing nullptr; callers append it before exec_program.
    std::vector<std::string> build_replay_recorder_args(const ReplayRecorderArgsInput &input);

    struct ScreenshotArgsInput {
        std::string capture_target;   // -w
        std::string image_quality;    // -q
        std::string output_file;      // -o
        int image_width = 0;
        int image_height = 0;
        bool change_image_resolution = false;
        bool record_cursor = true;
        std::string scaler_mode;
        int cas_sharpness = 20;
        bool restore_portal_session = false;
    };

    // Core screenshot argument list. Uses ScreenshotConfig scaler/sharpen,
    // never the Record page's values.
    std::vector<std::string> build_screenshot_recorder_args(const ScreenshotArgsInput &input);

    // Pure helper for SettingsPage: the checkbox is authoritative, but when
    // it is absent (older UI code/tests) fall back to the selected preset.
    bool resolve_change_video_resolution(bool checkbox_checked, bool checkbox_available, const std::string &selected_preset);

    // "auto" means CFR on Windows (MP4 players/VLC handle constant timestamps
    // best) and VFR on Linux (keeps the desktop-portal/content pipeline as
    // before). Explicit "cfr"/"vfr"/"content" are returned unchanged.
    std::string normalize_framerate_mode(const std::string &mode);
}
