#include "../include/Config.hpp"
#include "../include/Utils.hpp"
#include "../include/GsrInfo.hpp"
#include "../include/GlobalHotkeys/GlobalHotkeys.hpp"
#include "../external/picojson.h"
#include <variant>
#include <limits>
#include <limits.h>
#include <inttypes.h>
#ifndef _WIN32
#include <libgen.h>
#endif
#include <string.h>
#include <assert.h>
#include <mglpp/window/Keyboard.hpp>
#ifdef _WIN32
#include <windows.h>
#endif

#define FORMAT_I32 "%" PRIi32
#define FORMAT_I64 "%" PRIi64
#define FORMAT_U32 "%" PRIu32

namespace gsr {
    static const std::string_view legacy_add_audio_track_tag = "[add_audio_track]";

    static std::vector<mgl::Keyboard::Key> hotkey_modifiers_to_mgl_keys(uint32_t modifiers) {
        std::vector<mgl::Keyboard::Key> result;
        if(modifiers & HOTKEY_MOD_LCTRL)
            result.push_back(mgl::Keyboard::LControl);
        if(modifiers & HOTKEY_MOD_LSHIFT)
            result.push_back(mgl::Keyboard::LShift);
        if(modifiers & HOTKEY_MOD_LALT)
            result.push_back(mgl::Keyboard::LAlt);
        if(modifiers & HOTKEY_MOD_LSUPER)
            result.push_back(mgl::Keyboard::LSystem);
        if(modifiers & HOTKEY_MOD_RCTRL)
            result.push_back(mgl::Keyboard::RControl);
        if(modifiers & HOTKEY_MOD_RSHIFT)
            result.push_back(mgl::Keyboard::RShift);
        if(modifiers & HOTKEY_MOD_RALT)
            result.push_back(mgl::Keyboard::RAlt);
        if(modifiers & HOTKEY_MOD_RSUPER)
            result.push_back(mgl::Keyboard::RSystem);
        return result;
    }

    static void string_remove_all(std::string &str, const std::string &substr) {
        size_t index = 0;
        while(true) {
            index = str.find(substr, index);
            if(index == std::string::npos)
                break;
            str.erase(index, substr.size());
        }
    }

    ReplayStartupMode replay_startup_string_to_type(const char *startup_mode_str) {
        if(strcmp(startup_mode_str, "dont_turn_on_automatically") == 0)
            return ReplayStartupMode::DONT_TURN_ON_AUTOMATICALLY;
        else if(strcmp(startup_mode_str, "turn_on_at_system_startup") == 0)
            return ReplayStartupMode::TURN_ON_AT_SYSTEM_STARTUP;
        else if(strcmp(startup_mode_str, "turn_on_at_fullscreen") == 0 || strcmp(startup_mode_str, "turn_on_at_game_launch") == 0)
            return ReplayStartupMode::TURN_ON_AT_GAME_LAUNCH;
        else
            return ReplayStartupMode::DONT_TURN_ON_AUTOMATICALLY;
    }

    bool ConfigHotkey::operator==(const ConfigHotkey &other) const {
        return key == other.key && modifiers == other.modifiers;
    }

    bool ConfigHotkey::operator!=(const ConfigHotkey &other) const {
        return !operator==(other);
    }

    std::string ConfigHotkey::to_string(bool spaces, bool modifier_side) const {
        std::string result;

        const std::vector<mgl::Keyboard::Key> modifier_keys = hotkey_modifiers_to_mgl_keys(modifiers);
        std::string modifier_str;
        for(const mgl::Keyboard::Key modifier_key : modifier_keys) {
            if(!result.empty()) {
                if(spaces)
                    result += " + ";
                else
                    result += "+";
            }

            modifier_str = mgl::Keyboard::key_to_string(modifier_key);
            if(!modifier_side) {
                string_remove_all(modifier_str, "Left ");
                string_remove_all(modifier_str, "Right ");
            }
            result += modifier_str;
        }

        if(key != 0) {
            if(!result.empty()) {
                if(spaces)
                    result += " + ";
                else
                    result += "+";
            }
            result += mgl::Keyboard::key_to_string((mgl::Keyboard::Key)key);
        }

        return result;
    }

    bool JoystickHotkey::operator==(const JoystickHotkey &other) const {
        return buttons == other.buttons && hold == other.hold;
    }

    bool JoystickHotkey::operator!=(const JoystickHotkey &other) const {
        return !operator==(other);
    }

    bool AudioTrack::operator==(const AudioTrack &other) const {
        return audio_inputs == other.audio_inputs && application_audio_invert == other.application_audio_invert;
    }

    bool AudioTrack::operator!=(const AudioTrack &other) const {
        return !operator==(other);
    }

    Config::Config(const SupportedCaptureOptions &capture_options) {
        const std::string default_videos_save_directory = get_videos_dir();
        const std::string default_pictures_save_directory = get_pictures_dir();

        set_hotkeys_to_default();
        set_joystick_hotkeys_to_default();

        streaming_config.record_options.video_quality = "custom";
        streaming_config.record_options.audio_tracks_list.push_back({"",std::vector<std::string>{"default_output"}, false});
        streaming_config.record_options.video_bitrate = 8000;

        record_config.save_directory = default_videos_save_directory;
        record_config.record_options.audio_tracks_list.push_back({"",std::vector<std::string>{"default_output"}, false});
        record_config.record_options.video_bitrate = 40000;

        replay_config.record_options.video_quality = "custom";
        replay_config.save_directory = default_videos_save_directory;
        replay_config.record_options.audio_tracks_list.push_back({"",std::vector<std::string>{"default_output"}, false});
        replay_config.record_options.video_bitrate = 40000;

        screenshot_config.save_directory = default_pictures_save_directory;

        video_editor_config.save_directory = default_videos_save_directory;

        if(!capture_options.monitors.empty()) {
            streaming_config.record_options.record_area_option = "focused_monitor";
            record_config.record_options.record_area_option = "focused_monitor";
            replay_config.record_options.record_area_option = "focused_monitor";
            screenshot_config.record_area_option = "focused_monitor";
        }
    }

    void Config::set_hotkeys_to_default() {
        streaming_config.start_stop_hotkey = {mgl::Keyboard::F8, HOTKEY_MOD_LALT};

        record_config.start_stop_hotkey = {mgl::Keyboard::F9, HOTKEY_MOD_LALT};
        record_config.pause_unpause_hotkey = {mgl::Keyboard::F7, HOTKEY_MOD_LALT};
        record_config.start_stop_region_hotkey = {mgl::Keyboard::F9, HOTKEY_MOD_LCTRL};
        record_config.start_stop_window_hotkey = {mgl::Keyboard::F9, HOTKEY_MOD_LSHIFT};

        replay_config.start_stop_hotkey = {mgl::Keyboard::F10, HOTKEY_MOD_LALT | HOTKEY_MOD_LSHIFT};
        replay_config.save_hotkey = {mgl::Keyboard::F10, HOTKEY_MOD_LALT};
        replay_config.save_custom_replay_hotkey = {mgl::Keyboard::F10, HOTKEY_MOD_LCTRL};
        replay_config.save_1_min_hotkey = {mgl::Keyboard::Unknown, 0};
        replay_config.save_10_min_hotkey = {mgl::Keyboard::Unknown, 0};

        screenshot_config.take_screenshot_hotkey = {mgl::Keyboard::Printscreen, 0};
        screenshot_config.take_screenshot_region_hotkey = {mgl::Keyboard::Printscreen, HOTKEY_MOD_LCTRL};
        screenshot_config.take_screenshot_window_hotkey = {mgl::Keyboard::Printscreen, HOTKEY_MOD_LSHIFT};

        main_config.show_hide_hotkey = {mgl::Keyboard::Z, HOTKEY_MOD_LALT};

        // TODO: Change the hotkey code (default values) to check if the hotkey is already configured.
        // If it's already configured then unset the hotkey (0 values).
        // The user can either set the hotkeys or click the button to set the hotkeys to default to automatically set them.
    }

    void Config::set_joystick_hotkeys_to_default() {
        main_config.joystick_toggle_show_hotkey = {"guide+menu", false};
        main_config.joystick_toggle_replay_hotkey = {"guide+dpad_right", false};
        main_config.joystick_save_replay_hotkey = {"guide+dpad_down", false};
        main_config.joystick_save_1_min_replay_hotkey = {"guide+a", false};
        main_config.joystick_save_10_min_replay_hotkey = {"guide+y", false};
        main_config.joystick_toggle_record_hotkey = {"guide+dpad_left", false};
        main_config.joystick_record_pause_unpause_hotkey = {"", false};
        main_config.joystick_stream_start_stop_hotkey = {"", false};
        main_config.joystick_take_screenshot_hotkey = {"guide+dpad_up", false};
    }

    static std::optional<KeyValue> parse_key_value(std::string_view line) {
        const size_t space_index = line.find(' ');
        if(space_index == std::string_view::npos)
            return std::nullopt;
        return KeyValue{line.substr(0, space_index), line.substr(space_index + 1)};
    }

    using ConfigValue = std::variant<bool*, std::string*, int32_t*, ConfigHotkey*, JoystickHotkey*, std::vector<std::string>*, std::vector<AudioTrack>*>;

    static std::map<std::string_view, ConfigValue> get_config_options(Config &config) {
        return {
            {"main.config_file_version", &config.main_config.config_file_version},
            {"main.software_encoding_warning_shown", &config.main_config.software_encoding_warning_shown},
            {"main.wayland_warning_shown", &config.main_config.wayland_warning_shown},
            {"main.exclude_metadata", &config.main_config.exclude_metadata},
            {"main.rounded_corners", &config.main_config.rounded_corners},
            {"main.show_tray_icon", &config.main_config.show_tray_icon},
            {"main.hotkeys_enable_option", &config.main_config.hotkeys_enable_option},
            {"main.joystick_hotkeys_enable_option", &config.main_config.joystick_hotkeys_enable_option},
            {"main.joystick_button_icons", &config.main_config.joystick_button_icons},
            {"main.joystick_toggle_show_hotkey", &config.main_config.joystick_toggle_show_hotkey},
            {"main.joystick_toggle_replay_hotkey", &config.main_config.joystick_toggle_replay_hotkey},
            {"main.joystick_save_replay_hotkey", &config.main_config.joystick_save_replay_hotkey},
            {"main.joystick_save_1_min_replay_hotkey", &config.main_config.joystick_save_1_min_replay_hotkey},
            {"main.joystick_save_10_min_replay_hotkey", &config.main_config.joystick_save_10_min_replay_hotkey},
            {"main.joystick_toggle_record_hotkey", &config.main_config.joystick_toggle_record_hotkey},
            {"main.joystick_record_pause_unpause_hotkey", &config.main_config.joystick_record_pause_unpause_hotkey},
            {"main.joystick_stream_start_stop_hotkey", &config.main_config.joystick_stream_start_stop_hotkey},
            {"main.joystick_take_screenshot_hotkey", &config.main_config.joystick_take_screenshot_hotkey},
            {"main.tint_color", &config.main_config.tint_color},
            {"main.notification_speed", &config.main_config.notification_speed},
            {"main.language", &config.main_config.language},
            {"main.show_hide_hotkey", &config.main_config.show_hide_hotkey},

            {"streaming.record_options.record_area_option", &config.streaming_config.record_options.record_area_option},
            {"streaming.record_options.record_area_width", &config.streaming_config.record_options.record_area_width},
            {"streaming.record_options.record_area_height", &config.streaming_config.record_options.record_area_height},
            {"streaming.record_options.video_width", &config.streaming_config.record_options.video_width},
            {"streaming.record_options.video_height", &config.streaming_config.record_options.video_height},
            {"streaming.record_options.fps", &config.streaming_config.record_options.fps},
            {"streaming.record_options.video_bitrate", &config.streaming_config.record_options.video_bitrate},
            {"streaming.record_options.change_video_resolution", &config.streaming_config.record_options.change_video_resolution},
            {"streaming.record_options.audio_track_item", &config.streaming_config.record_options.audio_tracks_list},
            {"streaming.record_options.mic_volume", &config.streaming_config.record_options.mic_volume},
            {"streaming.record_options.system_volume", &config.streaming_config.record_options.system_volume},
            {"streaming.record_options.app_volume", &config.streaming_config.record_options.app_volume},
            {"streaming.record_options.color_range", &config.streaming_config.record_options.color_range},
            {"streaming.record_options.pixel_format", &config.streaming_config.record_options.pixel_format},
            {"streaming.record_options.video_quality", &config.streaming_config.record_options.video_quality},
            {"streaming.record_options.codec", &config.streaming_config.record_options.video_codec},
            {"streaming.record_options.audio_codec", &config.streaming_config.record_options.audio_codec},
            {"streaming.record_options.framerate_mode", &config.streaming_config.record_options.framerate_mode},
            {"streaming.record_options.advanced_view", &config.streaming_config.record_options.advanced_view},
            {"streaming.record_options.overclock", &config.streaming_config.record_options.overclock},
            {"streaming.record_options.record_cursor", &config.streaming_config.record_options.record_cursor},
            {"streaming.record_options.restore_portal_session", &config.streaming_config.record_options.restore_portal_session},
            {"streaming.record_options.remember_portal_window", &config.streaming_config.record_options.remember_portal_window},
            {"streaming.record_options.scaler_mode", &config.streaming_config.record_options.scaler_mode},
            {"streaming.record_options.cas_sharpness", &config.streaming_config.record_options.cas_sharpness},
            {"streaming.record_options.audio_limiter_enabled", &config.streaming_config.record_options.audio_limiter_enabled},
            {"streaming.record_options.mic_noise_suppression_enabled", &config.streaming_config.record_options.mic_noise_suppression_enabled},
            {"streaming.record_options.low_power_mode", &config.streaming_config.record_options.low_power_mode},
            {"streaming.record_options.enable_vulkan_video_encoding", &config.streaming_config.record_options.enable_vulkan_video_encoding},
            {"streaming.record_options.webcam_source", &config.streaming_config.record_options.webcam_source},
            {"streaming.record_options.webcam_flip_horizontally", &config.streaming_config.record_options.webcam_flip_horizontally},
            {"streaming.record_options.webcam_video_format", &config.streaming_config.record_options.webcam_video_format},
            {"streaming.record_options.webcam_camera_width", &config.streaming_config.record_options.webcam_camera_width},
            {"streaming.record_options.webcam_camera_height", &config.streaming_config.record_options.webcam_camera_height},
            {"streaming.record_options.webcam_camera_fps", &config.streaming_config.record_options.webcam_camera_fps},
            {"streaming.record_options.webcam_x", &config.streaming_config.record_options.webcam_x},
            {"streaming.record_options.webcam_y", &config.streaming_config.record_options.webcam_y},
            {"streaming.record_options.webcam_width", &config.streaming_config.record_options.webcam_width},
            {"streaming.record_options.webcam_height", &config.streaming_config.record_options.webcam_height},
            {"streaming.record_options.show_notifications", &config.streaming_config.record_options.show_notifications},
            {"streaming.record_options.use_led_indicator", &config.streaming_config.record_options.use_led_indicator},
            {"streaming.service", &config.streaming_config.streaming_service},
            {"streaming.youtube.key", &config.streaming_config.youtube.stream_key},
            {"streaming.twitch.key", &config.streaming_config.twitch.stream_key},
            {"streaming.rumble.key", &config.streaming_config.rumble.stream_key},
            {"streaming.kick.url", &config.streaming_config.kick.stream_url},
            {"streaming.kick.key", &config.streaming_config.kick.stream_key},
            {"streaming.whip.url", &config.streaming_config.whip.url},
            {"streaming.whip.bearer_token", &config.streaming_config.whip.bearer_token},
            {"streaming.custom.url", &config.streaming_config.custom.url},
            {"streaming.custom.key", &config.streaming_config.custom.key},
            {"streaming.custom.container", &config.streaming_config.custom.container},
            {"streaming.start_stop_hotkey", &config.streaming_config.start_stop_hotkey},

            {"record.record_options.record_area_option", &config.record_config.record_options.record_area_option},
            {"record.record_options.record_area_width", &config.record_config.record_options.record_area_width},
            {"record.record_options.record_area_height", &config.record_config.record_options.record_area_height},
            {"record.record_options.video_width", &config.record_config.record_options.video_width},
            {"record.record_options.video_height", &config.record_config.record_options.video_height},
            {"record.record_options.fps", &config.record_config.record_options.fps},
            {"record.record_options.video_bitrate", &config.record_config.record_options.video_bitrate},
            {"record.record_options.change_video_resolution", &config.record_config.record_options.change_video_resolution},
            {"record.record_options.audio_track_item", &config.record_config.record_options.audio_tracks_list},
            {"record.record_options.mic_volume", &config.record_config.record_options.mic_volume},
            {"record.record_options.system_volume", &config.record_config.record_options.system_volume},
            {"record.record_options.app_volume", &config.record_config.record_options.app_volume},
            {"record.record_options.color_range", &config.record_config.record_options.color_range},
            {"record.record_options.pixel_format", &config.record_config.record_options.pixel_format},
            {"record.record_options.video_quality", &config.record_config.record_options.video_quality},
            {"record.record_options.codec", &config.record_config.record_options.video_codec},
            {"record.record_options.audio_codec", &config.record_config.record_options.audio_codec},
            {"record.record_options.framerate_mode", &config.record_config.record_options.framerate_mode},
            {"record.record_options.advanced_view", &config.record_config.record_options.advanced_view},
            {"record.record_options.overclock", &config.record_config.record_options.overclock},
            {"record.record_options.record_cursor", &config.record_config.record_options.record_cursor},
            {"record.record_options.restore_portal_session", &config.record_config.record_options.restore_portal_session},
            {"record.record_options.remember_portal_window", &config.record_config.record_options.remember_portal_window},
            {"record.record_options.scaler_mode", &config.record_config.record_options.scaler_mode},
            {"record.record_options.cas_sharpness", &config.record_config.record_options.cas_sharpness},
            {"record.record_options.audio_limiter_enabled", &config.record_config.record_options.audio_limiter_enabled},
            {"record.record_options.mic_noise_suppression_enabled", &config.record_config.record_options.mic_noise_suppression_enabled},
            {"record.record_options.low_power_mode", &config.record_config.record_options.low_power_mode},
            {"record.record_options.enable_vulkan_video_encoding", &config.record_config.record_options.enable_vulkan_video_encoding},
            {"record.record_options.webcam_source", &config.record_config.record_options.webcam_source},
            {"record.record_options.webcam_flip_horizontally", &config.record_config.record_options.webcam_flip_horizontally},
            {"record.record_options.webcam_video_format", &config.record_config.record_options.webcam_video_format},
            {"record.record_options.webcam_camera_width", &config.record_config.record_options.webcam_camera_width},
            {"record.record_options.webcam_camera_height", &config.record_config.record_options.webcam_camera_height},
            {"record.record_options.webcam_camera_fps", &config.record_config.record_options.webcam_camera_fps},
            {"record.record_options.webcam_x", &config.record_config.record_options.webcam_x},
            {"record.record_options.webcam_y", &config.record_config.record_options.webcam_y},
            {"record.record_options.webcam_width", &config.record_config.record_options.webcam_width},
            {"record.record_options.webcam_height", &config.record_config.record_options.webcam_height},
            {"record.record_options.show_notifications", &config.record_config.record_options.show_notifications},
            {"record.record_options.use_led_indicator", &config.record_config.record_options.use_led_indicator},
            {"record.save_video_in_game_folder", &config.record_config.save_video_in_game_folder},
            {"record.name_video_file_after_game", &config.record_config.name_video_file_after_game},
            {"record.organize_into_folders", &config.record_config.organize_into_folders},
            {"record.name_after_captured_application", &config.record_config.name_after_captured_application},
            {"record.custom_script", &config.record_config.custom_script},
            {"record.save_directory", &config.record_config.save_directory},
            {"record.container", &config.record_config.container},
            {"record.start_stop_hotkey", &config.record_config.start_stop_hotkey},
            {"record.pause_unpause_hotkey", &config.record_config.pause_unpause_hotkey},
            {"record.start_stop_region_hotkey", &config.record_config.start_stop_region_hotkey},
            {"record.start_stop_window_hotkey", &config.record_config.start_stop_window_hotkey},

            {"replay.record_options.record_area_option", &config.replay_config.record_options.record_area_option},
            {"replay.record_options.record_area_width", &config.replay_config.record_options.record_area_width},
            {"replay.record_options.record_area_height", &config.replay_config.record_options.record_area_height},
            {"replay.record_options.video_width", &config.replay_config.record_options.video_width},
            {"replay.record_options.video_height", &config.replay_config.record_options.video_height},
            {"replay.record_options.fps", &config.replay_config.record_options.fps},
            {"replay.record_options.video_bitrate", &config.replay_config.record_options.video_bitrate},
            {"replay.record_options.change_video_resolution", &config.replay_config.record_options.change_video_resolution},
            {"replay.record_options.audio_track_item", &config.replay_config.record_options.audio_tracks_list},
            {"replay.record_options.mic_volume", &config.replay_config.record_options.mic_volume},
            {"replay.record_options.system_volume", &config.replay_config.record_options.system_volume},
            {"replay.record_options.app_volume", &config.replay_config.record_options.app_volume},
            {"replay.record_options.color_range", &config.replay_config.record_options.color_range},
            {"replay.record_options.pixel_format", &config.replay_config.record_options.pixel_format},
            {"replay.record_options.video_quality", &config.replay_config.record_options.video_quality},
            {"replay.record_options.codec", &config.replay_config.record_options.video_codec},
            {"replay.record_options.audio_codec", &config.replay_config.record_options.audio_codec},
            {"replay.record_options.framerate_mode", &config.replay_config.record_options.framerate_mode},
            {"replay.record_options.advanced_view", &config.replay_config.record_options.advanced_view},
            {"replay.record_options.overclock", &config.replay_config.record_options.overclock},
            {"replay.record_options.record_cursor", &config.replay_config.record_options.record_cursor},
            {"replay.record_options.restore_portal_session", &config.replay_config.record_options.restore_portal_session},
            {"replay.record_options.remember_portal_window", &config.replay_config.record_options.remember_portal_window},
            {"replay.record_options.scaler_mode", &config.replay_config.record_options.scaler_mode},
            {"replay.record_options.cas_sharpness", &config.replay_config.record_options.cas_sharpness},
            {"replay.record_options.audio_limiter_enabled", &config.replay_config.record_options.audio_limiter_enabled},
            {"replay.record_options.mic_noise_suppression_enabled", &config.replay_config.record_options.mic_noise_suppression_enabled},
            {"replay.record_options.low_power_mode", &config.replay_config.record_options.low_power_mode},
            {"replay.record_options.enable_vulkan_video_encoding", &config.replay_config.record_options.enable_vulkan_video_encoding},
            {"replay.record_options.webcam_source", &config.replay_config.record_options.webcam_source},
            {"replay.record_options.webcam_flip_horizontally", &config.replay_config.record_options.webcam_flip_horizontally},
            {"replay.record_options.webcam_video_format", &config.replay_config.record_options.webcam_video_format},
            {"replay.record_options.webcam_camera_width", &config.replay_config.record_options.webcam_camera_width},
            {"replay.record_options.webcam_camera_height", &config.replay_config.record_options.webcam_camera_height},
            {"replay.record_options.webcam_camera_fps", &config.replay_config.record_options.webcam_camera_fps},
            {"replay.record_options.webcam_x", &config.replay_config.record_options.webcam_x},
            {"replay.record_options.webcam_y", &config.replay_config.record_options.webcam_y},
            {"replay.record_options.webcam_width", &config.replay_config.record_options.webcam_width},
            {"replay.record_options.webcam_height", &config.replay_config.record_options.webcam_height},
            {"replay.record_options.show_notifications", &config.replay_config.record_options.show_notifications},
            {"replay.record_options.use_led_indicator", &config.replay_config.record_options.use_led_indicator},
            {"replay.turn_on_replay_automatically_mode", &config.replay_config.turn_on_replay_automatically_mode},
            {"replay.save_video_in_game_folder", &config.replay_config.save_video_in_game_folder},
            {"replay.name_video_file_after_game", &config.replay_config.name_video_file_after_game},
            {"replay.organize_into_folders", &config.replay_config.organize_into_folders},
            {"replay.name_after_captured_application", &config.replay_config.name_after_captured_application},
            {"replay.custom_script", &config.replay_config.custom_script},
            {"replay.restart_replay_on_save", &config.replay_config.restart_replay_on_save},
            {"replay.ask_capture_source_on_start", &config.replay_config.ask_capture_source_on_start},
            {"replay.only_start_replay_if_power_supply_connected", &config.replay_config.only_start_replay_if_power_supply_connected},
            {"replay.save_directory", &config.replay_config.save_directory},
            {"replay.container", &config.replay_config.container},
            {"replay.time", &config.replay_config.replay_time},
            {"replay.replay_storage", &config.replay_config.replay_storage},
            {"replay.start_stop_hotkey", &config.replay_config.start_stop_hotkey},
            {"replay.save_hotkey", &config.replay_config.save_hotkey},
            {"replay.save_custom_replay_hotkey", &config.replay_config.save_custom_replay_hotkey},
            {"replay.save_1_min_hotkey", &config.replay_config.save_1_min_hotkey},
            {"replay.save_10_min_hotkey", &config.replay_config.save_10_min_hotkey},

            {"screenshot.record_area_option", &config.screenshot_config.record_area_option},
            {"screenshot.image_width", &config.screenshot_config.image_width},
            {"screenshot.image_height", &config.screenshot_config.image_height},
            {"screenshot.change_image_resolution", &config.screenshot_config.change_image_resolution},
            {"screenshot.image_quality", &config.screenshot_config.image_quality},
            {"screenshot.image_format", &config.screenshot_config.image_format},
            {"screenshot.record_cursor", &config.screenshot_config.record_cursor},
            {"screenshot.scaler_mode", &config.screenshot_config.scaler_mode},
            {"screenshot.cas_sharpness", &config.screenshot_config.cas_sharpness},
            {"screenshot.save_screenshot_in_game_folder", &config.screenshot_config.save_screenshot_in_game_folder},
            {"screenshot.name_screenshot_file_after_game", &config.screenshot_config.name_screenshot_file_after_game},
            {"screenshot.organize_into_folders", &config.screenshot_config.organize_into_folders},
            {"screenshot.name_after_captured_application", &config.screenshot_config.name_after_captured_application},
            {"screenshot.save_screenshot_to_clipboard", &config.screenshot_config.save_screenshot_to_clipboard},
            {"screenshot.save_screenshot_to_disk", &config.screenshot_config.save_screenshot_to_disk},
            {"screenshot.show_notifications", &config.screenshot_config.show_notifications},
            {"screenshot.use_led_indicator", &config.screenshot_config.use_led_indicator},
            {"screenshot.save_directory", &config.screenshot_config.save_directory},
            {"screenshot.take_screenshot_hotkey", &config.screenshot_config.take_screenshot_hotkey},
            {"screenshot.take_screenshot_region_hotkey", &config.screenshot_config.take_screenshot_region_hotkey},
            {"screenshot.take_screenshot_window_hotkey", &config.screenshot_config.take_screenshot_window_hotkey},
            {"screenshot.custom_script", &config.screenshot_config.custom_script},

            {"video_editor.only_play_sections", &config.video_editor_config.only_play_sections},
            {"video_editor.volume", &config.video_editor_config.volume},
            {"video_editor.precise_cutting", &config.video_editor_config.precise_cutting},
            {"video_editor.device", &config.video_editor_config.device},
            {"video_editor.gpu", &config.video_editor_config.gpu},
            {"video_editor.save_in_same_directory_as_video", &config.video_editor_config.save_in_same_directory_as_video},
            {"video_editor.save_directory", &config.video_editor_config.save_directory},
            {"video_editor.recorded_videos_tab", &config.video_editor_config.recorded_videos_tab},
        };
    }

    bool Config::operator==(const Config &other) {
        const auto config_options = get_config_options(*this);
        const auto config_options_other = get_config_options(const_cast<Config&>(other));
        for(auto it : config_options) {
            auto it_other = config_options_other.find(it.first);
            if(it_other == config_options_other.end() || it_other->second.index() != it.second.index())
                return false;

            if(!std::visit([&](auto *value) { return *value == *std::get<decltype(value)>(it_other->second); }, it.second))
                return false;
        }
        return true;
    }

    bool Config::operator!=(const Config &other) {
        return !operator==(other);
    }

    // TODO: Remove all of these in the future
    static void upgrade_deprecated_config_options(Config &config) {
        bool modified = false;

        if(config.replay_config.turn_on_replay_automatically_mode == "turn_on_at_fullscreen") {
            config.replay_config.turn_on_replay_automatically_mode = "turn_on_at_game_launch";
            modified = true;
        }

        if(config.video_editor_config.device.empty()) {
            config.video_editor_config.device = config.video_editor_config.gpu;
            config.video_editor_config.gpu.clear();
        }

        if(config.main_config.config_file_version <= 2) {
            if(config.record_config.save_video_in_game_folder)
                config.record_config.organize_into_folders = "yes";

            if(config.record_config.name_video_file_after_game)
                config.record_config.name_after_captured_application = "yes";

            if(config.replay_config.save_video_in_game_folder)
                config.replay_config.organize_into_folders = "yes";

            if(config.replay_config.name_video_file_after_game)
                config.replay_config.name_after_captured_application = "yes";

            if(config.screenshot_config.save_screenshot_in_game_folder)
                config.screenshot_config.organize_into_folders = "yes";

            if(config.screenshot_config.name_screenshot_file_after_game)
                config.screenshot_config.name_after_captured_application = "yes";

            modified = true;
        }

        if(modified) {
            fprintf(stderr, "Info: sgsr-ui: upgraded the config file to the new format\n");
            save_config(config);
        }
    }

    template <typename T>
    static bool json_to_integer(const picojson::value &json, T &out) {
        if(!json.is<double>())
            return false;

        const double value = json.get<double>();
        if(!(value >= (double)std::numeric_limits<T>::min() && value < (double)std::numeric_limits<T>::max() + 1.0))
            return false;

        out = (T)value;
        return true;
    }

    static picojson::value to_json(bool value) {
        return picojson::value(value);
    }

    static picojson::value to_json(const std::string &value) {
        return picojson::value(value);
    }

    static picojson::value to_json(int32_t value) {
        return picojson::value((double)value);
    }

    static picojson::value to_json(const ConfigHotkey &hotkey) {
        picojson::object result;
        result["key"] = picojson::value((double)hotkey.key);
        result["modifiers"] = picojson::value((double)hotkey.modifiers);
        return picojson::value(std::move(result));
    }

    static picojson::value to_json(const JoystickHotkey &hotkey) {
        picojson::object result;
        result["buttons"] = to_json(hotkey.buttons);
        result["hold"] = to_json(hotkey.hold);
        return picojson::value(std::move(result));
    }

    template <typename T>
    static picojson::value to_json(const std::vector<T> &items) {
        picojson::array result;
        for(const T &item : items) {
            result.push_back(to_json(item));
        }
        return picojson::value(std::move(result));
    }

    static picojson::value to_json(const AudioTrack &audio_track) {
        picojson::object result;
        result["name"] = to_json(audio_track.name);
        result["audio_inputs"] = to_json(audio_track.audio_inputs);
        result["application_audio_invert"] = to_json(audio_track.application_audio_invert);
        return picojson::value(std::move(result));
    }

    static bool from_json(const picojson::value &json, bool &out) {
        if(!json.is<bool>())
            return false;
        out = json.get<bool>();
        return true;
    }

    static bool from_json(const picojson::value &json, std::string &out) {
        if(!json.is<std::string>())
            return false;
        out = json.get<std::string>();
        return true;
    }

    static bool from_json(const picojson::value &json, int32_t &out) {
        return json_to_integer(json, out);
    }

    static bool from_json(const picojson::value &json, ConfigHotkey &hotkey) {
        return json.is<picojson::object>()
            && json_to_integer(json.get("key"), hotkey.key)
            && json_to_integer(json.get("modifiers"), hotkey.modifiers);
    }

    static bool from_json(const picojson::value &json, JoystickHotkey &hotkey) {
        return json.is<picojson::object>()
            && from_json(json.get("buttons"), hotkey.buttons)
            && from_json(json.get("hold"), hotkey.hold);
    }

    template <typename T>
    static bool from_json(const picojson::value &json, std::vector<T> &out) {
        if(!json.is<picojson::array>())
            return false;

        std::vector<T> result;
        for(const picojson::value &item_json : json.get<picojson::array>()) {
            T item;
            if(!from_json(item_json, item))
                return false;
            result.push_back(std::move(item));
        }

        out = std::move(result);
        return true;
    }

    static bool from_json(const picojson::value &json, AudioTrack &audio_track) {
        return json.is<picojson::object>()
            && from_json(json.get("name"), audio_track.name)
            && from_json(json.get("audio_inputs"), audio_track.audio_inputs)
            && from_json(json.get("application_audio_invert"), audio_track.application_audio_invert);
    }

    static const picojson::value* json_find_path(const picojson::value &root, std::string_view path) {
        const picojson::value *node = &root;
        string_split_char(path, '.', [&](std::string_view key) {
            if(!node->is<picojson::object>()) {
                node = nullptr;
                return false;
            }

            const picojson::object &object = node->get<picojson::object>();
            auto it = object.find(std::string(key));
            node = it == object.end() ? nullptr : &it->second;
            return node != nullptr;
        });
        return node;
    }

    static picojson::value& json_create_path(picojson::object &root, std::string_view path) {
        picojson::object *object = &root;
        size_t index = 0;
        while(true) {
            const size_t dot_index = path.find('.', index);
            picojson::value &child = (*object)[std::string(path.substr(index, dot_index - index))];
            if(dot_index == std::string_view::npos)
                return child;

            if(!child.is<picojson::object>())
                child = picojson::value(picojson::object());

            object = &child.get<picojson::object>();
            index = dot_index + 1;
        }
    }

    static std::string get_config_path() {
        return get_config_dir() + "/config_ui";
    }

    static bool is_legacy_config_format(const std::string &file_content) {
        const size_t first_char_index = file_content.find_first_not_of(" \t\r\n");
        return first_char_index == std::string::npos || file_content[first_char_index] != '{';
    }

    static void parse_config_legacy_format(const std::string &file_content, Config &config) {
        config.streaming_config.record_options.audio_tracks_list.clear();
        config.record_config.record_options.audio_tracks_list.clear();
        config.replay_config.record_options.audio_tracks_list.clear();

        auto config_options = get_config_options(config);

        string_split_char(file_content, '\n', [&](std::string_view line) {
            const std::optional<KeyValue> key_value = parse_key_value(line);
            if(!key_value) {
                fprintf(stderr, "Warning: Invalid config option format: %.*s\n", (int)line.size(), line.data());
                return true;
            }

            if(key_value->key.empty() || key_value->value.empty())
                return true;

            auto it = config_options.find(key_value->key);
            if(it == config_options.end() || std::holds_alternative<JoystickHotkey*>(it->second))
                return true;

            if(std::holds_alternative<bool*>(it->second)) {
                *std::get<bool*>(it->second) = key_value->value == "true";
            } else if(std::holds_alternative<std::string*>(it->second)) {
                std::get<std::string*>(it->second)->assign(key_value->value.data(), key_value->value.size());
            } else if(std::holds_alternative<int32_t*>(it->second)) {
                std::string value_str(key_value->value);
                int32_t *value = std::get<int32_t*>(it->second);
                if(sscanf(value_str.c_str(), FORMAT_I32, value) != 1) {
                    fprintf(stderr, "Warning: Invalid config option value for %.*s\n", (int)key_value->key.size(), key_value->key.data());
                    *value = 0;
                }
            } else if(std::holds_alternative<ConfigHotkey*>(it->second)) {
                std::string value_str(key_value->value);
                ConfigHotkey *config_hotkey = std::get<ConfigHotkey*>(it->second);
                if(sscanf(value_str.c_str(), FORMAT_I64 " " FORMAT_U32, &config_hotkey->key, &config_hotkey->modifiers) != 2) {
                    fprintf(stderr, "Warning: Invalid config option value for %.*s\n", (int)key_value->key.size(), key_value->key.data());
                    config_hotkey->key = 0;
                    config_hotkey->modifiers = 0;
                }
            } else if(std::holds_alternative<std::vector<std::string>*>(it->second)) {
                std::string array_value(key_value->value);
                std::get<std::vector<std::string>*>(it->second)->push_back(std::move(array_value));
            } else if(std::holds_alternative<std::vector<AudioTrack>*>(it->second)) {
                const size_t space_index = key_value->value.find(' ');
                if(space_index == std::string_view::npos) {
                    fprintf(stderr, "Warning: Invalid config option value for %.*s\n", (int)key_value->key.size(), key_value->key.data());
                    return true;
                }

                const bool application_audio_invert = key_value->value.substr(0, space_index) == "true";
                const std::string_view audio_input = key_value->value.substr(space_index + 1);
                std::vector<AudioTrack> &audio_tracks = *std::get<std::vector<AudioTrack>*>(it->second);

                if(starts_with(audio_input, legacy_add_audio_track_tag)) {
                    audio_tracks.push_back({"", std::vector<std::string>{}, application_audio_invert});
                } else if(!audio_tracks.empty()) {
                    audio_tracks.back().application_audio_invert = application_audio_invert;
                    if(starts_with(audio_input, "name:"))
                        audio_tracks.back().name = audio_input.substr(5);
                    else
                        audio_tracks.back().audio_inputs.emplace_back(audio_input);
                }
            } else {
                assert(false);
            }

            return true;
        });
    }

    static bool parse_config_json(const std::string &file_content, Config &config) {
        picojson::value root_json;
        const std::string parse_err = picojson::parse(root_json, file_content);
        if(!parse_err.empty()) {
            fprintf(stderr, "Warning: Failed to parse config file, error: %s\n", parse_err.c_str());
            return false;
        }

        if(!root_json.is<picojson::object>()) {
            fprintf(stderr, "Warning: Failed to parse config file, expected root to be an object\n");
            return false;
        }

        for(auto &it : get_config_options(config)) {
            const picojson::value *value_json = json_find_path(root_json, it.first);
            if(!value_json)
                continue;

            const bool success = std::visit([&](auto *value) {
                auto parsed_value = *value;
                if(!from_json(*value_json, parsed_value))
                    return false;
                *value = std::move(parsed_value);
                return true;
            }, it.second);

            if(!success)
                fprintf(stderr, "Warning: Invalid config option value for %.*s\n", (int)it.first.size(), it.first.data());
        }

        return true;
    }

    std::optional<Config> read_config_from_file(const std::string &filepath, const SupportedCaptureOptions &capture_options) {
        std::optional<Config> config;

        std::string file_content;
        if(!file_get_content(filepath.c_str(), file_content)) {
            fprintf(stderr, "Warning: Failed to read config file: %s\n", filepath.c_str());
            return config;
        }

        config = Config(capture_options);
        if(is_legacy_config_format(file_content))
            parse_config_legacy_format(file_content, config.value());
        else if(!parse_config_json(file_content, config.value()))
            return std::nullopt;

        upgrade_deprecated_config_options(config.value());
        return config;
    }

    std::optional<Config> read_config(const SupportedCaptureOptions &capture_options) {
        return read_config_from_file(get_config_path(), capture_options);
    }

    std::string config_to_json(Config &config) {
        config.main_config.config_file_version = GSR_CONFIG_FILE_VERSION;
        picojson::object root_json;
        for(auto &it : get_config_options(config)) {
            json_create_path(root_json, it.first) = std::visit([](auto *value) { return to_json(*value); }, it.second);
        }
        return picojson::value(std::move(root_json)).serialize(true);
    }

    bool config_from_json(const std::string &json, Config &config) {
        return parse_config_json(json, config);
    }

    bool write_config_file_atomically(const std::string &filepath, const std::string &content) {
#ifdef _WIN32
        // Write to a sibling temporary file first. MoveFileExW replaces the
        // destination atomically, so readers never observe a partial config.
        const std::string temp_filepath = filepath + ".tmp-" + std::to_string(GetCurrentProcessId());
        if(!file_overwrite(temp_filepath.c_str(), content)) {
            file_remove(temp_filepath.c_str());
            return false;
        }

        if(!file_rename(temp_filepath.c_str(), filepath.c_str())) {
            file_remove(temp_filepath.c_str());
            return false;
        }
        return true;
#else
        return file_overwrite(filepath.c_str(), content);
#endif
    }

    void save_config(Config &config) {
        const std::string config_path = get_config_path();

        std::string dir = filepath_get_directory(config_path.c_str());
        std::vector<char> dir_buffer(dir.begin(), dir.end());
        dir_buffer.push_back('\0');

        if(create_directory_recursive(dir_buffer.data()) != 0) {
            fprintf(stderr, "Warning: Failed to create config directory: %s\n", dir.c_str());
            return;
        }

        const std::string json = config_to_json(config);
        if(!write_config_file_atomically(config_path, json))
            fprintf(stderr, "Warning: Failed to write config file: %s\n", config_path.c_str());
    }
}
