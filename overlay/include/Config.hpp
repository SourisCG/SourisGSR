
#pragma once

#include <stdint.h>
#include <string>
#include <vector>
#include <optional>

#define GSR_CONFIG_FILE_VERSION 3

namespace gsr {
    struct SupportedCaptureOptions;

    enum class ReplayStartupMode {
        DONT_TURN_ON_AUTOMATICALLY,
        TURN_ON_AT_SYSTEM_STARTUP,
        TURN_ON_AT_GAME_LAUNCH
    };

    ReplayStartupMode replay_startup_string_to_type(const char *startup_mode_str);

    struct ConfigHotkey {
        int64_t key = 0;        // Mgl key
        uint32_t modifiers = 0; // HotkeyModifier

        bool operator==(const ConfigHotkey &other) const;
        bool operator!=(const ConfigHotkey &other) const;

        std::string to_string(bool spaces = true, bool modifier_side = true) const;
    };

    struct JoystickHotkey {
        std::string buttons; // ControllerButton names joined by +, for example "guide+dpad_up". Empty if the hotkey is not set
        bool hold = false;   // Trigger the hotkey after the buttons have been held for a while instead of immediately

        bool operator==(const JoystickHotkey &other) const;
        bool operator!=(const JoystickHotkey &other) const;
    };

    struct AudioTrack {
        std::string name;
        std::vector<std::string> audio_inputs; // ids
        bool application_audio_invert = false;

        bool operator==(const AudioTrack &other) const;
        bool operator!=(const AudioTrack &other) const;
    };

    struct RecordOptions {
        std::string record_area_option = "screen";
        int32_t record_area_width = 0;
        int32_t record_area_height = 0;
        int32_t video_width = 0;
        int32_t video_height = 0;
        int32_t fps = 60;
        int32_t video_bitrate = 8000;
        bool change_video_resolution = false;
        std::vector<AudioTrack> audio_tracks_list;
        // SourisGSR (deprecated): global recording-only volumes 0-100.
        // The overlay UI is per-track-only now (each input row has its own
        // 0-100 stored as |vol=NN|); these fields are only still parsed so
        // old configs load, and are always reset to 100 on save. The engine
        // keeps -mic/-system/-app-volume as CLI/SDK fallbacks.
        int32_t mic_volume = 100;
        int32_t system_volume = 100;
        int32_t app_volume = 100;
        std::string color_range = "limited";
        std::string pixel_format = "yuv420";
        std::string video_quality = "very_high";
        std::string video_codec = "auto";
        std::string audio_codec = "opus";
        std::string framerate_mode = "auto";
        bool advanced_view = false;
        bool overclock = false;
        bool record_cursor = true;
        bool restore_portal_session = true;
        bool remember_portal_window = false;
        std::string scaler_mode = "lanczos";
        int32_t cas_sharpness = 20;
        bool audio_limiter_enabled = true;
        bool mic_noise_suppression_enabled = false;
        bool low_power_mode = false;
        bool enable_vulkan_video_encoding = false;

        std::string webcam_source;
        bool webcam_flip_horizontally = false;
        std::string webcam_video_format = "auto";
        int32_t webcam_camera_width = 0;
        int32_t webcam_camera_height = 0;
        int32_t webcam_camera_fps = 0;
        int32_t webcam_x = 0; // A value between 0 and 100 (percentage)
        int32_t webcam_y = 0; // A value between 0 and 100 (percentage)
        int32_t webcam_width = 30; // A value between 0 and 100 (percentage), 0 = Don't scale it
        int32_t webcam_height = 30; // A value between 0 and 100 (percentage), 0 = Don't scale it

        bool show_notifications = true;
        bool use_led_indicator = false;
    };

    struct MainConfig {
        int32_t config_file_version = GSR_CONFIG_FILE_VERSION;
        bool software_encoding_warning_shown = false;
        bool wayland_warning_shown = false;
        bool exclude_metadata = false;
        // SourisGSR: system tray icon integrated in sgsr-ui (never in the SDK).
        bool rounded_corners = true;
        bool show_tray_icon = true;
        std::string hotkeys_enable_option = "enable_hotkeys";
        std::string joystick_hotkeys_enable_option = "disable_hotkeys";
        std::string joystick_button_icons = "generic";
        JoystickHotkey joystick_toggle_show_hotkey;
        JoystickHotkey joystick_toggle_replay_hotkey;
        JoystickHotkey joystick_save_replay_hotkey;
        JoystickHotkey joystick_save_1_min_replay_hotkey;
        JoystickHotkey joystick_save_10_min_replay_hotkey;
        JoystickHotkey joystick_toggle_record_hotkey;
        JoystickHotkey joystick_record_pause_unpause_hotkey;
        JoystickHotkey joystick_stream_start_stop_hotkey;
        JoystickHotkey joystick_take_screenshot_hotkey;
        std::string tint_color;
        std::string notification_speed = "normal";
        std::string language;
        ConfigHotkey show_hide_hotkey;
    };

    struct YoutubeStreamConfig {
        std::string stream_key;
    };

    struct TwitchStreamConfig {
        std::string stream_key;
    };

    struct RumbleStreamConfig {
        std::string stream_key;
    };

    struct KickStreamConfig {
        std::string stream_url;
        std::string stream_key;
    };

    struct CustomStreamConfig {
        std::string url;
        std::string key;
        std::string container = "flv";
    };

    struct WhipStreamConfig {
        std::string url;
        std::string bearer_token;
    };

    struct StreamingConfig {
        RecordOptions record_options;
        std::string streaming_service = "twitch";
        YoutubeStreamConfig youtube;
        TwitchStreamConfig twitch;
        RumbleStreamConfig rumble;
        KickStreamConfig kick;
        WhipStreamConfig whip;
        CustomStreamConfig custom;
        ConfigHotkey start_stop_hotkey;
    };

    struct RecordConfig {
        RecordOptions record_options;

        // TODO: Remove these in the future
        bool save_video_in_game_folder = false;
        bool name_video_file_after_game = false;

        std::string organize_into_folders = "yes_only_games";
        std::string name_after_captured_application = "yes";
        std::string custom_script;

        std::string save_directory;
        std::string container = "mp4";
        ConfigHotkey start_stop_hotkey;
        ConfigHotkey pause_unpause_hotkey;
        ConfigHotkey start_stop_region_hotkey;
        ConfigHotkey start_stop_window_hotkey;
    };

    struct ReplayConfig {
        RecordOptions record_options;
        std::string turn_on_replay_automatically_mode = "dont_turn_on_automatically";

        // TODO: Remove these in the future
        bool save_video_in_game_folder = false;
        bool name_video_file_after_game = false;

        std::string organize_into_folders = "yes_only_games";
        std::string name_after_captured_application = "yes";
        std::string custom_script;

        bool restart_replay_on_save = false;
        // Windows: ask which monitor/window to capture every time Instant
        // Replay is explicitly activated. Linux keeps its existing
        // portal/region flow and defaults this to false.
#ifdef _WIN32
        bool ask_capture_source_on_start = true;
#else
        bool ask_capture_source_on_start = false;
#endif
        bool only_start_replay_if_power_supply_connected = false;
        std::string save_directory;
        std::string container = "mp4";
        int32_t replay_time = 60;
        std::string replay_storage = "ram";
        ConfigHotkey start_stop_hotkey;
        ConfigHotkey save_hotkey;
        ConfigHotkey save_custom_replay_hotkey;
        ConfigHotkey save_1_min_hotkey;
        ConfigHotkey save_10_min_hotkey;
    };

    struct ScreenshotConfig {
        std::string record_area_option = "screen";
        int32_t image_width = 0;
        int32_t image_height = 0;
        bool change_image_resolution = false;
        std::string image_quality = "very_high";
        std::string image_format = "jpg";
        bool record_cursor = true;
        bool restore_portal_session = true;
        bool remember_portal_window = false;
        std::string scaler_mode = "lanczos";
        int32_t cas_sharpness = 20;
        bool audio_limiter_enabled = true;
        bool mic_noise_suppression_enabled = false;

        // TODO: Remove these in the future
        bool save_screenshot_in_game_folder = false;
        bool name_screenshot_file_after_game = false;

        std::string organize_into_folders = "yes_only_games";
        std::string name_after_captured_application = "yes";

        bool save_screenshot_to_clipboard = false;
        bool save_screenshot_to_disk = true;
        bool show_notifications = true;
        bool use_led_indicator = false;
        std::string save_directory;
        ConfigHotkey take_screenshot_hotkey;
        ConfigHotkey take_screenshot_region_hotkey;
        ConfigHotkey take_screenshot_window_hotkey; // Or desktop portal, on wayland

        std::string custom_script;
    };

    struct VideoEditorConfig {
        bool only_play_sections = false;
        int32_t volume = 100;
        bool precise_cutting = true;
        std::string device;
        bool save_in_same_directory_as_video = true;
        std::string save_directory;
        std::string recorded_videos_tab = "all";

        // TODO: Remove this in the future
        std::string gpu = "auto";
    };

    struct Config {
        Config(const SupportedCaptureOptions &capture_options);
        bool operator==(const Config &other);
        bool operator!=(const Config &other);

        void set_hotkeys_to_default();
        void set_joystick_hotkeys_to_default();

        MainConfig main_config;
        StreamingConfig streaming_config;
        RecordConfig record_config;
        ReplayConfig replay_config;
        ScreenshotConfig screenshot_config;
        VideoEditorConfig video_editor_config;
    };

    std::optional<Config> read_config(const SupportedCaptureOptions &capture_options);
    void save_config(Config &config);

    // Testable serialization helpers. They use the same JSON schema as the
    // real config file. |write_config_file_atomically| writes a sibling
    // temporary file and renames it over the destination so a crash can never
    // leave a truncated config behind.
    std::string config_to_json(Config &config);
    bool config_from_json(const std::string &json, Config &config);
    bool write_config_file_atomically(const std::string &filepath, const std::string &content);
    std::optional<Config> read_config_from_file(const std::string &filepath, const SupportedCaptureOptions &capture_options);
}
