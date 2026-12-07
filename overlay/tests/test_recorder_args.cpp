#include "../include/RecorderArgs.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#define CHECK(expr) do { \
    if(!(expr)) { \
        std::fprintf(stderr, "FAILED: %s (%s:%d)\n", #expr, __FILE__, __LINE__); \
        return 1; \
    } \
} while(0)

using namespace gsr;

static bool has_flag(const std::vector<std::string> &args, const char *flag) {
    for(const std::string &arg : args) {
        if(arg == flag)
            return true;
    }
    return false;
}

static std::string value_of(const std::vector<std::string> &args, const char *flag) {
    for(size_t i = 0; i + 1 < args.size(); ++i) {
        if(args[i] == flag)
            return args[i + 1];
    }
    return std::string();
}

static CommonRecorderArgsInput make_common() {
    CommonRecorderArgsInput input;
    input.record_options.record_area_option = "monitor:\\\\\\\\.\\\\DISPLAY1";
    input.record_options.video_quality = "custom";
    input.record_options.video_bitrate = 40000;
    input.record_options.change_video_resolution = true;
    input.record_options.scaler_mode = "lanczos";
    input.record_options.cas_sharpness = 77;
    input.record_options.record_cursor = true;
    input.record_options.color_range = "limited";
    input.record_options.pixel_format = "yuv420";
    input.record_options.framerate_mode = "auto";
    input.record_options.video_codec = "auto";
    input.record_options.audio_codec = "opus";
    input.record_options.audio_limiter_enabled = true;
    input.record_options.mic_noise_suppression_enabled = false;
    input.record_options.low_power_mode = false;
    input.audio_tracks = {"default_output|vol=100", "default_input|vol=80"};
    input.video_bitrate = "40000";
    input.resolution = "1920x1080";
    return input;
}

int main() {
    std::printf("=== RECORDER ARGS TESTS ===\n");

    // Auto must be CFR on Windows for player compatibility and VFR on Linux.
#ifdef _WIN32
    const char *expected_auto_mode = "cfr";
#else
    const char *expected_auto_mode = "vfr";
#endif
    CHECK(normalize_framerate_mode("auto") == expected_auto_mode);
    CHECK(normalize_framerate_mode("cfr") == "cfr");
    CHECK(normalize_framerate_mode("vfr") == "vfr");
    CHECK(normalize_framerate_mode("content") == "content");
    CHECK(normalize_framerate_mode("") == "");

    // Checkbox is authoritative; preset only used as fallback.
    CHECK(resolve_change_video_resolution(true, true, "native") == true);
    CHECK(resolve_change_video_resolution(false, true, "1920x1080") == false);
    CHECK(resolve_change_video_resolution(false, false, "native") == false);
    CHECK(resolve_change_video_resolution(false, false, "1920x1080") == true);

    // Regression: checkbox checked + preset "native" must still emit -s when
    // the user typed a custom width/height (old save_common dropped it).
    {
        CommonRecorderArgsInput regression = make_common();
        regression.record_options.record_area_option = "screen";
        regression.record_options.change_video_resolution =
            resolve_change_video_resolution(true, true, "native");
        regression.resolution = "1234x567";
        const std::vector<std::string> regression_args = build_common_recorder_args(regression);
        CHECK(value_of(regression_args, "-s") == "1234x567");
    }

    // Common args.
    CommonRecorderArgsInput common = make_common();
    std::vector<std::string> args = build_common_recorder_args(common);
    CHECK(value_of(args, "-bm") == "cbr");
    CHECK(value_of(args, "-q") == "40000");
    CHECK(value_of(args, "-s") == "1920x1080");
    CHECK(value_of(args, "-scaler") == "lanczos");
    CHECK(value_of(args, "-sharpen") == "77");
    CHECK(value_of(args, "-audio-limiter") == "yes");
    CHECK(value_of(args, "-mic-noise-suppression") == "no");
    CHECK(!has_flag(args, "-region"));
    CHECK(!has_flag(args, "-ipc"));

    // Multiple -a values must all be present.
    int audio_count = 0;
    for(size_t i = 0; i < args.size(); ++i) {
        if(args[i] == "-a")
            ++audio_count;
    }
    CHECK(audio_count == 2);

    // Non-custom quality uses the preset, not -bm/-bitrate.
    common.record_options.video_quality = "very_high";
    args = build_common_recorder_args(common);
    CHECK(value_of(args, "-q") == "very_high");
    CHECK(!has_flag(args, "-bm"));

    // Region + Windows IPC + restore portal + low power + metadata.
    CommonRecorderArgsInput region = make_common();
    region.record_options.record_area_option = "region";
    region.record_options.change_video_resolution = false;
    region.record_options.remember_portal_window = true;
    region.record_options.restore_portal_session = true;
    region.record_options.low_power_mode = true;
    region.main_config.exclude_metadata = true;
    region.region_command = "100x200+10+20";
    region.ipc_path = "C:\\temp\\sgsr.sock";
    args = build_common_recorder_args(region);
    CHECK(value_of(args, "-region") == "100x200+10+20");
    CHECK(value_of(args, "-ipc") == "C:\\temp\\sgsr.sock");
    CHECK(value_of(args, "-restore-portal-session") == "yes");
    CHECK(value_of(args, "-low-power") == "yes");
    CHECK(value_of(args, "-exclude-metadata") == "yes");
    CHECK(!has_flag(args, "-s"));

    // A forced window capture must not restore a stale portal session.
    region.allow_portal_restore = false;
    args = build_common_recorder_args(region);
    CHECK(!has_flag(args, "-restore-portal-session"));

    // Full replay args requested by the overlay.
    ReplayRecorderArgsInput replay;
    replay.common = make_common();
    replay.common.ipc_path = "C:\\temp\\ipc.sock";
    replay.capture_source = "window:4660";
    replay.container = "mp4";
    replay.audio_codec = "opus";
    replay.color_range = "limited";
    replay.pixel_format = "yuv420";
    replay.framerate_mode = "auto";
    replay.video_codec = "auto";
    replay.encoder = "gpu";
    replay.fps = 60;
    replay.replay_time = 60;
    replay.record_cursor = true;
    replay.restart_replay_on_save = false;
    replay.replay_storage = "ram";
    replay.output_directory = "C:\\Videos";
    replay.recording_output_directory = "C:\\Videos\\Records";

    args = build_replay_recorder_args(replay);
    CHECK(args.front() == "sgsr");
    CHECK(value_of(args, "-w") == "window:4660");
    CHECK(value_of(args, "-c") == "mp4");
    CHECK(value_of(args, "-k") == "auto");
    CHECK(value_of(args, "-encoder") == "gpu");
    CHECK(value_of(args, "-pixfmt") == "yuv420");
    CHECK(value_of(args, "-cr") == "limited");
    CHECK(value_of(args, "-fm") == "auto");
    CHECK(value_of(args, "-f") == "60");
    CHECK(value_of(args, "-r") == "60");
    CHECK(value_of(args, "-cursor") == "yes");
    CHECK(value_of(args, "-replay-storage") == "ram");
    CHECK(value_of(args, "-o") == "C:\\Videos");
    CHECK(value_of(args, "-ro") == "C:\\Videos\\Records");
    CHECK(value_of(args, "-bm") == "cbr");
    CHECK(value_of(args, "-q") == "40000");
    CHECK(value_of(args, "-s") == "1920x1080");
    CHECK(value_of(args, "-scaler") == "lanczos");
    CHECK(value_of(args, "-sharpen") == "77");
    CHECK(value_of(args, "-ipc") == "C:\\temp\\ipc.sock");
    CHECK(!has_flag(args, "-restart-replay-on-save"));

    replay.restart_replay_on_save = true;
    args = build_replay_recorder_args(replay);
    CHECK(value_of(args, "-restart-replay-on-save") == "yes");

    replay.common.record_options.video_quality = "very_high";
    args = build_replay_recorder_args(replay);
    CHECK(value_of(args, "-q") == "very_high");
    CHECK(!has_flag(args, "-bm"));

    // Screenshot args must use ScreenshotConfig scaler/sharpen, not Record's.
    ScreenshotArgsInput screenshot;
    screenshot.capture_target = "monitor:\\\\.\\DISPLAY1";
    screenshot.image_quality = "high";
    screenshot.output_file = "C:\\Pictures\\shot.jpg";
    screenshot.image_width = 1280;
    screenshot.image_height = 720;
    screenshot.change_image_resolution = true;
    screenshot.record_cursor = false;
    screenshot.scaler_mode = "area";
    screenshot.cas_sharpness = 91;
    screenshot.restore_portal_session = true;
    args = build_screenshot_recorder_args(screenshot);
    CHECK(value_of(args, "-w") == "monitor:\\\\.\\DISPLAY1");
    CHECK(value_of(args, "-q") == "high");
    CHECK(value_of(args, "-o") == "C:\\Pictures\\shot.jpg");
    CHECK(value_of(args, "-s") == "1280x720");
    CHECK(value_of(args, "-scaler") == "area");
    CHECK(value_of(args, "-sharpen") == "91");
    CHECK(value_of(args, "-cursor") == "no");
    CHECK(value_of(args, "-restore-portal-session") == "yes");

    std::printf("=== ALL RECORDER ARGS TESTS PASSED ===\n");
    return 0;
}
