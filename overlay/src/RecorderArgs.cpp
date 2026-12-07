#include "../include/RecorderArgs.hpp"

namespace gsr {
    static void append_arg(std::vector<std::string> &args, const char *key, const std::string &value) {
        args.emplace_back(key);
        args.emplace_back(value);
    }

    std::vector<std::string> build_common_recorder_args(const CommonRecorderArgsInput &input) {
        const RecordOptions &record_options = input.record_options;
        std::vector<std::string> args;

        if(record_options.video_quality == "custom") {
            append_arg(args, "-bm", "cbr");
            append_arg(args, "-q", input.video_bitrate);
        } else {
            append_arg(args, "-q", record_options.video_quality);
        }

        if(input.record_options.record_area_option == "focused" || record_options.change_video_resolution) {
            if(!input.resolution.empty())
                append_arg(args, "-s", input.resolution);
        }

        for(const std::string &audio_track : input.audio_tracks)
            append_arg(args, "-a", audio_track);

        if(input.allow_portal_restore && record_options.remember_portal_window && record_options.restore_portal_session) {
            // Windows window picker targets are already explicit; the portal
            // restore flag is only meaningful for Linux portal capture, but
            // the flag is harmless and kept for parity with previous behavior.
            append_arg(args, "-restore-portal-session", "yes");
        }

        if(!record_options.scaler_mode.empty())
            append_arg(args, "-scaler", record_options.scaler_mode);

        append_arg(args, "-sharpen", std::to_string(record_options.cas_sharpness));

        append_arg(args, "-audio-limiter", record_options.audio_limiter_enabled ? "yes" : "no");
        append_arg(args, "-mic-noise-suppression", record_options.mic_noise_suppression_enabled ? "yes" : "no");

        if(record_options.low_power_mode)
            append_arg(args, "-low-power", "yes");

        if(input.main_config.exclude_metadata)
            append_arg(args, "-exclude-metadata", "yes");

        if(input.record_options.record_area_option == "region" && !input.region_command.empty())
            append_arg(args, "-region", input.region_command);

        if(!input.ipc_path.empty())
            append_arg(args, "-ipc", input.ipc_path);

        return args;
    }

    std::vector<std::string> build_replay_recorder_args(const ReplayRecorderArgsInput &input) {
        std::vector<std::string> args = {
            "sgsr",
            "-w", input.capture_source,
            "-c", input.container,
            "-ac", input.audio_codec,
            "-cursor", input.record_cursor ? "yes" : "no",
            "-cr", input.color_range,
            "-pixfmt", input.pixel_format,
            "-fm", input.framerate_mode,
            "-k", input.video_codec,
            "-encoder", input.encoder,
            "-f", std::to_string(input.fps),
            "-r", std::to_string(input.replay_time),
            "-v", "no",
            "-fallback-cpu-encoding", "yes",
            "-o", input.output_directory
        };

        if(input.restart_replay_on_save)
            append_arg(args, "-restart-replay-on-save", "yes");

        append_arg(args, "-replay-storage", input.replay_storage);

        const std::vector<std::string> common_args = build_common_recorder_args(input.common);
        args.insert(args.end(), common_args.begin(), common_args.end());

        append_arg(args, "-ro", input.recording_output_directory);
        return args;
    }

    std::vector<std::string> build_screenshot_recorder_args(const ScreenshotArgsInput &input) {
        std::vector<std::string> args = {
            "sgsr",
            "-w", input.capture_target,
            "-cursor", input.record_cursor ? "yes" : "no",
            "-v", "no",
            "-q", input.image_quality,
            "-o", input.output_file
        };

        if(input.change_image_resolution)
            append_arg(args, "-s", std::to_string(input.image_width) + "x" + std::to_string(input.image_height));

        if(!input.scaler_mode.empty())
            append_arg(args, "-scaler", input.scaler_mode);

        append_arg(args, "-sharpen", std::to_string(input.cas_sharpness));

        if(input.restore_portal_session)
            append_arg(args, "-restore-portal-session", "yes");

        return args;
    }

    bool resolve_change_video_resolution(bool checkbox_checked, bool checkbox_available, const std::string &selected_preset) {
        if(checkbox_available)
            return checkbox_checked;
        return selected_preset != "native";
    }

    std::string normalize_framerate_mode(const std::string &mode) {
        if(mode != "auto")
            return mode;
#ifdef _WIN32
        return "cfr";
#else
        return "vfr";
#endif
    }
}
