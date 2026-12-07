#include "../include/Config.hpp"
#include "../include/GsrInfo.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#ifdef _WIN32
#include <windows.h>
#endif

#define CHECK(expr) do { \
    if(!(expr)) { \
        std::fprintf(stderr, "FAILED: %s (%s:%d)\n", #expr, __FILE__, __LINE__); \
        return 1; \
    } \
} while(0)

int main() {
    std::printf("=== CONFIG ROUNDTRIP / ATOMIC SAVE TESTS ===\n");

    gsr::SupportedCaptureOptions capture_options;
    gsr::Config config(capture_options);

#ifdef _WIN32
    // Default must be true only on Windows (Linux keeps its portal flow).
    CHECK(config.replay_config.ask_capture_source_on_start == true);
#endif

    config.replay_config.ask_capture_source_on_start = false;
    config.replay_config.restart_replay_on_save = false;
    config.replay_config.replay_time = 123;
    config.replay_config.replay_storage = "disk";
    config.replay_config.container = "mkv";
    config.replay_config.record_options.fps = 144;
    config.replay_config.record_options.video_width = 2560;
    config.replay_config.record_options.video_height = 1440;
    config.replay_config.record_options.change_video_resolution = true;
    config.screenshot_config.scaler_mode = "area";
    config.screenshot_config.cas_sharpness = 91;
    config.record_config.record_options.scaler_mode = "bicubic";
    config.record_config.record_options.cas_sharpness = 12;

    const std::string json = gsr::config_to_json(config);
    CHECK(!json.empty());

    gsr::Config parsed(capture_options);
    CHECK(gsr::config_from_json(json, parsed));
    CHECK(parsed.replay_config.ask_capture_source_on_start == false);
    CHECK(parsed.replay_config.restart_replay_on_save == false);
    CHECK(parsed.replay_config.replay_time == 123);
    CHECK(parsed.replay_config.replay_storage == "disk");
    CHECK(parsed.replay_config.container == "mkv");
    CHECK(parsed.replay_config.record_options.fps == 144);
    CHECK(parsed.replay_config.record_options.video_width == 2560);
    CHECK(parsed.replay_config.record_options.video_height == 1440);
    CHECK(parsed.replay_config.record_options.change_video_resolution == true);
    CHECK(parsed.screenshot_config.scaler_mode == "area");
    CHECK(parsed.screenshot_config.cas_sharpness == 91);
    CHECK(parsed.record_config.record_options.scaler_mode == "bicubic");
    CHECK(parsed.record_config.record_options.cas_sharpness == 12);

    // Round-trip the encoded JSON again to catch setters that drop fields.
    const std::string json2 = gsr::config_to_json(parsed);
    gsr::Config parsed2(capture_options);
    CHECK(gsr::config_from_json(json2, parsed2));
    CHECK(parsed2.screenshot_config.scaler_mode == "area");
    CHECK(parsed2.screenshot_config.cas_sharpness == 91);
    CHECK(parsed2.replay_config.ask_capture_source_on_start == false);

    // Atomic save to a real temporary file, then read it back.
    std::error_code ec;
    const std::filesystem::path temp_dir = std::filesystem::temp_directory_path(ec);
    CHECK(!ec);
    const std::filesystem::path config_path = temp_dir / ("sgsr-ui-config-test-" + std::to_string(GetCurrentProcessId()) + ".json");
    std::filesystem::remove(config_path, ec);

    CHECK(gsr::write_config_file_atomically(config_path.string(), json));
    CHECK(std::filesystem::exists(config_path));

    const std::filesystem::path leftover = temp_dir / (config_path.filename().string() + ".tmp-" + std::to_string(GetCurrentProcessId()));
    CHECK(!std::filesystem::exists(leftover));

    std::optional<gsr::Config> loaded = gsr::read_config_from_file(config_path.string(), capture_options);
    CHECK(loaded.has_value());
    CHECK(loaded->replay_config.replay_time == 123);
    CHECK(loaded->screenshot_config.scaler_mode == "area");
    CHECK(loaded->screenshot_config.cas_sharpness == 91);
    CHECK(loaded->replay_config.ask_capture_source_on_start == false);

    // Overwrite through the same atomic path and ensure it still parses.
    CHECK(gsr::write_config_file_atomically(config_path.string(), json2));
    loaded = gsr::read_config_from_file(config_path.string(), capture_options);
    CHECK(loaded.has_value());
    CHECK(loaded->replay_config.replay_storage == "disk");

    std::filesystem::remove(config_path, ec);
    std::printf("=== ALL CONFIG ROUNDTRIP TESTS PASSED ===\n");
    return 0;
}
