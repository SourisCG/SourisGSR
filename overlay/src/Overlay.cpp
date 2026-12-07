#include "../include/Overlay.hpp"
#include "../include/RecorderArgs.hpp"
#ifdef _WIN32
#include "../include/CaptureSourcePicker.hpp"
#endif
#include "../include/Theme.hpp"
#include "../include/Config.hpp"
#include "../include/Process.hpp"
#include "../include/Utils.hpp"
#include "../include/gui/StaticPage.hpp"
#include "../include/gui/DropdownButton.hpp"
#include "../include/gui/CustomRendererWidget.hpp"
#include "../include/gui/Image.hpp"
#include "../include/gui/Label.hpp"
#include "../include/gui/SettingsPage.hpp"
#include "../include/gui/ScreenshotSettingsPage.hpp"
#include "../include/gui/GlobalSettingsPage.hpp"
#include "../include/gui/RecordedVideosPage.hpp"
#include "../include/RecordedVideos.hpp"
#include "../include/gui/Utils.hpp"
#include "../include/Translation.hpp"
#include "../include/gui/PageStack.hpp"
#include "../include/WindowUtils.hpp"
#include "../include/GlobalHotkeys/GlobalHotkeys.hpp"
#include "../include/AudioMeter.hpp"

#ifdef _WIN32
#include "../include/Win32Compat.hpp"
#include "../include/GlobalHotkeys/GlobalHotkeysWin.hpp"
#include "../include/DesktopEnvironment/DesktopEnvironmentWin.hpp"
#include "../include/CursorTracker/CursorTrackerWin.hpp"
#include "../include/Clipboard/ClipboardWin.hpp"
#include "../include/RegionSelector/RegionSelectorWin.hpp"
#else
#include "../include/DesktopEnvironment/DesktopEnvironmentWlroots.hpp"
#include "../include/DesktopEnvironment/DesktopEnvironmentKde.hpp"
#include "../include/DesktopEnvironment/DesktopEnvironmentGnome.hpp"
#include "../include/GlobalHotkeys/GlobalHotkeysLinux.hpp"
#include "../include/CursorTracker/CursorTrackerDrm.hpp"
#include "../include/CursorTracker/CursorTrackerHyprland.hpp"
#include "../include/CursorTracker/CursorTrackerNiri.hpp"
#include "../include/CursorTracker/CursorTrackerSway.hpp"
#include "../include/Clipboard/ClipboardWayland.hpp"
#include "../include/RegionSelector/RegionSelectorWayland.hpp"
#include <sys/wait.h>
#include <poll.h>
#include <malloc.h>
#include <unistd.h>
#include <wayland-client.h>
#endif

#include <string.h>
#include <assert.h>
#include <limits.h>
#include <fcntl.h>
#include <stdexcept>
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <inttypes.h>
#include <math.h>

#include <mglpp/system/Rect.hpp>
#include <mglpp/window/Event.hpp>
#include <mglpp/system/Utf8.hpp>

extern "C" {
#include <mgl/mgl.h>
}

namespace gsr {
    static const mgl::Color bg_color(0, 0, 0, 100);
    static const double force_window_on_top_timeout_seconds = 1.0;
    static const double replay_status_update_check_timeout_seconds = 1.5;
    static const double saving_notification_timeout_seconds = 0.5;
    static const double short_notification_timeout_seconds = 2.0;
    static const double notification_timeout_seconds = 3.0;
    static const double notification_error_timeout_seconds = 5.0;
    static const double cursor_tracker_update_timeout_seconds = 0.1;
    static const double game_tracker_status_check_timeout_seconds = 2.0;
    static const double ui_timers_update_interval_seconds = 1.0;
    static const uint32_t ui_timer_replay = 1 << 0;
    static const uint32_t ui_timer_recording = 1 << 1;
    static const uint32_t ui_timer_streaming = 1 << 2;

    static const Monitor* find_monitor_at_position(const std::vector<Monitor> &monitors, mgl::vec2i pos) {
        for(const Monitor &monitor : monitors) {
            if(mgl::IntRect(monitor.position, monitor.size).contains(pos))
                return &monitor;
        }
        return nullptr;
    }

    static const Monitor* find_monitor_by_name(const std::vector<Monitor> &monitors, const std::string &name) {
        for(const Monitor &monitor : monitors) {
            if(monitor_names_equal(monitor.name, name))
                return &monitor;
        }
        return nullptr;
    }

    static std::string get_power_supply_online_filepath() {
#ifdef _WIN32
        return "win32";
#else
        std::string result;
        const char *paths[] = {
            "/sys/class/power_supply/ADP0/online",
            "/sys/class/power_supply/ADP1/online",
            "/sys/class/power_supply/AC/online",
            "/sys/class/power_supply/ACAD/online"
        };
        for(const char *power_supply_online_filepath : paths) {
            if(access(power_supply_online_filepath, F_OK) == 0) {
                result = power_supply_online_filepath;
                break;
            }
        }
        return result;
#endif
    }

    static bool power_supply_is_connected(const char *power_supply_online_filepath) {
#ifdef _WIN32
        (void)power_supply_online_filepath;
        SYSTEM_POWER_STATUS power_status{};
        if(GetSystemPowerStatus(&power_status))
            return power_status.ACLineStatus == 1;
        return true;
#else
        int fd = open(power_supply_online_filepath, O_RDONLY);
        if(fd == -1)
            return false;

        char buf[1];
        const bool is_connected = read(fd, buf, 1) == 1 && buf[0] == '1';
        close(fd);
        return is_connected;
#endif
    }

    static bool are_all_audio_tracks_available_to_capture(const std::vector<AudioTrack> &audio_tracks) {
        const auto audio_devices = get_audio_devices();
        for(const AudioTrack &audio_track : audio_tracks) {
            for(const std::string &audio_input : audio_track.audio_inputs) {
                std::string_view audio_track_name(audio_input.c_str());
                const bool is_app_audio = starts_with(audio_track_name, "app:");
                if(is_app_audio)
                    continue;

                if(starts_with(audio_track_name, "device:"))
                    audio_track_name.remove_prefix(7);

                auto it = std::find_if(audio_devices.begin(), audio_devices.end(), [&](const auto &audio_device) {
                    return audio_device.name == audio_track_name;
                });
                if(it == audio_devices.end()) {
                    //fprintf(stderr, "Audio not ready\n");
                    return false;
                }
            }
        }
        return true;
    }

    static bool is_webcam_available_to_capture(const RecordOptions &record_options) {
        if(record_options.webcam_source.empty())
            return true;

        const auto cameras = get_v4l2_devices();
        for(const GsrCamera &camera : cameras) {
            if(camera.path == record_options.webcam_source)
                return true;
        }
        return false;
    }

    static Hotkey config_hotkey_to_hotkey(ConfigHotkey config_hotkey) {
        return {
            (uint32_t)mgl::Keyboard::key_to_x11_keysym((mgl::Keyboard::Key)config_hotkey.key),
            config_hotkey.modifiers
        };
    }

    static void bind_hotkeys(GlobalHotkeys *global_hotkeys, Overlay *overlay, bool enable_region_exit) {
        global_hotkeys->bind_key_press(
            config_hotkey_to_hotkey(overlay->get_config().main_config.show_hide_hotkey),
            "toggle_show", [overlay](const std::string &id) {
                fprintf(stderr, "pressed %s\n", id.c_str());
                overlay->toggle_show();
            });

        global_hotkeys->bind_key_press(
            config_hotkey_to_hotkey(overlay->get_config().record_config.start_stop_hotkey),
            "record", [overlay](const std::string &id) {
                fprintf(stderr, "pressed %s\n", id.c_str());
                overlay->toggle_record(RecordForceType::NONE);
            });

        global_hotkeys->bind_key_press(
            config_hotkey_to_hotkey(overlay->get_config().record_config.pause_unpause_hotkey),
            "pause", [overlay](const std::string &id) {
                fprintf(stderr, "pressed %s\n", id.c_str());
                overlay->toggle_pause();
            });

        global_hotkeys->bind_key_press(
            config_hotkey_to_hotkey(overlay->get_config().record_config.start_stop_region_hotkey),
            "record_region", [overlay](const std::string &id) {
                fprintf(stderr, "pressed %s\n", id.c_str());
                overlay->toggle_record(RecordForceType::REGION);
            });

        global_hotkeys->bind_key_press(
            config_hotkey_to_hotkey(overlay->get_config().record_config.start_stop_window_hotkey),
            "record_window", [overlay](const std::string &id) {
                fprintf(stderr, "pressed %s\n", id.c_str());
                overlay->toggle_record(RecordForceType::WINDOW);
            });

        global_hotkeys->bind_key_press(
            config_hotkey_to_hotkey(overlay->get_config().streaming_config.start_stop_hotkey),
            "stream", [overlay](const std::string &id) {
                fprintf(stderr, "pressed %s\n", id.c_str());
                overlay->toggle_stream();
            });

        global_hotkeys->bind_key_press(
            config_hotkey_to_hotkey(overlay->get_config().replay_config.start_stop_hotkey),
            "replay_start", [overlay](const std::string &id) {
                fprintf(stderr, "pressed %s\n", id.c_str());
                overlay->toggle_replay();
            });

        global_hotkeys->bind_key_press(
            config_hotkey_to_hotkey(overlay->get_config().replay_config.save_hotkey),
            "replay_save", [overlay](const std::string &id) {
                fprintf(stderr, "pressed %s\n", id.c_str());
                overlay->save_replay();
            });

        global_hotkeys->bind_key_press(
            config_hotkey_to_hotkey(overlay->get_config().replay_config.save_custom_replay_hotkey),
            "replay_save_custom", [overlay](const std::string &id) {
                fprintf(stderr, "pressed %s\n", id.c_str());
                overlay->save_replay_custom();
            });

        global_hotkeys->bind_key_press(
            config_hotkey_to_hotkey(overlay->get_config().replay_config.save_1_min_hotkey),
            "replay_save_1_min", [overlay](const std::string &id) {
                fprintf(stderr, "pressed %s\n", id.c_str());
                overlay->save_replay_1_min();
            });

        global_hotkeys->bind_key_press(
            config_hotkey_to_hotkey(overlay->get_config().replay_config.save_10_min_hotkey),
            "replay_save_10_min", [overlay](const std::string &id) {
                fprintf(stderr, "pressed %s\n", id.c_str());
                overlay->save_replay_10_min();
            });

        global_hotkeys->bind_key_press(
            config_hotkey_to_hotkey(overlay->get_config().screenshot_config.take_screenshot_hotkey),
            "take_screenshot", [overlay](const std::string &id) {
                fprintf(stderr, "pressed %s\n", id.c_str());
                overlay->take_screenshot();
            });

        global_hotkeys->bind_key_press(
            config_hotkey_to_hotkey(overlay->get_config().screenshot_config.take_screenshot_region_hotkey),
            "take_screenshot_region", [overlay](const std::string &id) {
                fprintf(stderr, "pressed %s\n", id.c_str());
                overlay->take_screenshot_region();
            });

        global_hotkeys->bind_key_press(
            config_hotkey_to_hotkey(overlay->get_config().screenshot_config.take_screenshot_window_hotkey),
            "take_screenshot_window", [overlay](const std::string &id) {
                fprintf(stderr, "pressed %s\n", id.c_str());
                overlay->take_screenshot_window();
            });

        global_hotkeys->bind_key_press(
            config_hotkey_to_hotkey(ConfigHotkey{ mgl::Keyboard::Key::Escape, HOTKEY_MOD_LCTRL | HOTKEY_MOD_LSHIFT | HOTKEY_MOD_LALT }),
            "exit", [overlay](const std::string &id) {
                fprintf(stderr, "pressed %s\n", id.c_str());
                overlay->exit();
            });

        if(enable_region_exit) {
            global_hotkeys->bind_key_press(
                config_hotkey_to_hotkey(ConfigHotkey{ mgl::Keyboard::Key::Escape }),
                "cancel_region_selection", [overlay](const std::string &id) {
                    fprintf(stderr, "pressed %s\n", id.c_str());
                    overlay->cancel_region_selection();
                });
        }
    }

#ifdef _WIN32
    static std::unique_ptr<GlobalHotkeysWin> register_windows_hotkeys(Overlay *overlay) {
        auto global_hotkeys = std::make_unique<GlobalHotkeysWin>();
        bind_hotkeys(global_hotkeys.get(), overlay, false);
        return global_hotkeys;
    }
#else
    static std::unique_ptr<GlobalHotkeysLinux> register_linux_hotkeys(Overlay *overlay, GlobalHotkeysLinux::GrabType grab_type, bool enable_region_exit) {
        auto global_hotkeys = std::make_unique<GlobalHotkeysLinux>(grab_type);
        if(!global_hotkeys->start())
            fprintf(stderr, "error: failed to start global hotkeys\n");

        bind_hotkeys(global_hotkeys.get(), overlay, enable_region_exit);
        global_hotkeys->on_gsr_ui_virtual_keyboard_grabbed = [overlay]() {
            overlay->global_hotkeys_ungrab_keyboard = true;
        };
        return global_hotkeys;
    }
#endif

    static std::vector<ControllerHotkeyBinding> get_joystick_hotkey_bindings(const MainConfig &main_config) {
        const std::pair<const char*, const JoystickHotkey*> hotkeys[] = {
            {"toggle_show", &main_config.joystick_toggle_show_hotkey},
            {"toggle_replay", &main_config.joystick_toggle_replay_hotkey},
            {"save_replay", &main_config.joystick_save_replay_hotkey},
            {"save_1_min_replay", &main_config.joystick_save_1_min_replay_hotkey},
            {"save_10_min_replay", &main_config.joystick_save_10_min_replay_hotkey},
            {"toggle_record", &main_config.joystick_toggle_record_hotkey},
            {"toggle_pause", &main_config.joystick_record_pause_unpause_hotkey},
            {"toggle_stream", &main_config.joystick_stream_start_stop_hotkey},
            {"take_screenshot", &main_config.joystick_take_screenshot_hotkey},
        };

        std::vector<ControllerHotkeyBinding> bindings;
        for(const auto &[action_id, hotkey] : hotkeys) {
            if(hotkey->buttons.empty())
                continue;

            const uint32_t buttons = controller_buttons_from_string(hotkey->buttons);
            if(buttons == 0) {
                fprintf(stderr, "Warning: invalid controller hotkey \"%s\" for %s, ignoring it\n", hotkey->buttons.c_str(), action_id);
                continue;
            }

            bool conflicts = false;
            for(const ControllerHotkeyBinding &binding : bindings) {
                if(controller_hotkeys_conflict(buttons, hotkey->hold, binding.buttons, binding.hold)) {
                    fprintf(stderr, "Warning: controller hotkey \"%s\" for %s conflicts with the hotkey for %s, ignoring it\n", hotkey->buttons.c_str(), action_id, binding.action_id.c_str());
                    conflicts = true;
                    break;
                }
            }

            if(!conflicts)
                bindings.push_back({action_id, buttons, hotkey->hold});
        }
        return bindings;
    }

    static std::unique_ptr<GlobalHotkeysJoystick> register_joystick_hotkeys(Overlay *overlay) {
        auto global_hotkeys_js = std::make_unique<GlobalHotkeysJoystick>();
        if(!global_hotkeys_js->start())
            fprintf(stderr, "Warning: failed to start joystick hotkeys\n");

        global_hotkeys_js->bind_action("toggle_show", [overlay](const std::string &id) {
            fprintf(stderr, "pressed %s\n", id.c_str());
            overlay->toggle_show();
        });

        global_hotkeys_js->bind_action("save_replay", [overlay](const std::string &id) {
            fprintf(stderr, "pressed %s\n", id.c_str());
            overlay->save_replay();
        });

        global_hotkeys_js->bind_action("save_1_min_replay", [overlay](const std::string &id) {
            fprintf(stderr, "pressed %s\n", id.c_str());
            overlay->save_replay_1_min();
        });

        global_hotkeys_js->bind_action("save_10_min_replay", [overlay](const std::string &id) {
            fprintf(stderr, "pressed %s\n", id.c_str());
            overlay->save_replay_10_min();
        });

        global_hotkeys_js->bind_action("take_screenshot", [overlay](const std::string &id) {
            fprintf(stderr, "pressed %s\n", id.c_str());
            overlay->take_screenshot();
        });

        global_hotkeys_js->bind_action("toggle_record", [overlay](const std::string &id) {
            fprintf(stderr, "pressed %s\n", id.c_str());
            overlay->toggle_record(RecordForceType::NONE);
        });

        global_hotkeys_js->bind_action("toggle_pause", [overlay](const std::string &id) {
            fprintf(stderr, "pressed %s\n", id.c_str());
            overlay->toggle_pause();
        });

        global_hotkeys_js->bind_action("toggle_stream", [overlay](const std::string &id) {
            fprintf(stderr, "pressed %s\n", id.c_str());
            overlay->toggle_stream();
        });

        global_hotkeys_js->bind_action("toggle_replay", [overlay](const std::string &id) {
            fprintf(stderr, "pressed %s\n", id.c_str());
            overlay->toggle_replay();
        });

        global_hotkeys_js->set_bindings(get_joystick_hotkey_bindings(overlay->get_config().main_config));
        return global_hotkeys_js;
    }

    static NotificationSpeed to_notification_speed(const std::string &notification_speed_str) {
        if(notification_speed_str == "slow")
            return NotificationSpeed::SLOW;
        else if(notification_speed_str == "normal")
            return NotificationSpeed::NORMAL;
        else if(notification_speed_str == "fast")
            return NotificationSpeed::FAST;
        else {
            assert(false);
            return NotificationSpeed::NORMAL;
        }
    }

        static const char *flatpak_gsr_game_tracker_path = "/var/lib/flatpak/app/com.sourisgsr.recorder/current/active/files/bin/sgsr-game-tracker";

    static pid_t launch_gsr_game_tracker(int *stdout_fd) {
        const bool is_flatpak = getenv("FLATPAK_ID") != nullptr;
        if(is_flatpak) {
            const char *args[] = { "flatpak-spawn", "--host", "--", flatpak_gsr_game_tracker_path, NULL };
            return exec_program(args, stdout_fd, false);
        } else {
            const char *args[] = { "sgsr-game-tracker", NULL };
            return exec_program(args, stdout_fd, false);
        }
    }

    Overlay::Overlay(std::string resources_path, GsrInfo gsr_info, SupportedCaptureOptions capture_options, egl_functions egl_funcs, struct wl_display *wayland_dpy) :
        resources_path(std::move(resources_path)),
        gsr_info(std::move(gsr_info)),
        egl_funcs(egl_funcs),
        config(capture_options),
        current_recording_config(capture_options),
        bg_screenshot_overlay({0.0f, 0.0f}),
        top_bar_background({0.0f, 0.0f}),
        close_button_widget({0.0f, 0.0f}),
        notification_popup(wayland_dpy)
    {
        // wayland_dpy is borrowed from main(); never disconnected here.
        this->wayland_dpy = wayland_dpy;

        gsr_icon_path = this->resources_path + "images/sourisgsr_logo.png";
        video_editor_icon_path = this->resources_path + "images/video_editor.png";

        video_editor_jobs = std::make_unique<VideoEditorJobs>(get_tool_path("gsr-video-editor"), saving_notification_timeout_seconds);
        video_editor_jobs->on_taking_long = [this](const std::string&) {
            show_notification(TR("Rendering the edited video, this might take some time"), notification_timeout_seconds, mgl::Color(255, 255, 255), get_color_theme().tint_color, NotificationType::VIDEO_EDITOR);
        };
        video_editor_jobs->on_finished = [this](const VideoEditorFinishedJob &finished_job) {
            on_video_edit_finished(finished_job);
        };

        key_bindings[0].key_event.code = mgl::Keyboard::Escape;
        key_bindings[0].key_event.key_states.alt = false;
        key_bindings[0].key_event.key_states.control = false;
        key_bindings[0].key_event.key_states.shift = false;
        key_bindings[0].key_event.key_states.system = false;
        key_bindings[0].callback = [this]() {
            page_stack.pop();
        };

        std::optional<Config> new_config = read_config(capture_options);
        if(new_config)
            config = std::move(new_config.value());

        init_color_theme(config, this->gsr_info);

        power_supply_online_filepath = get_power_supply_online_filepath();
        replay_startup_mode = replay_startup_string_to_type(config.replay_config.turn_on_replay_automatically_mode.c_str());
        set_notification_speed(to_notification_speed(config.main_config.notification_speed));

#ifdef _WIN32
        if(config.main_config.hotkeys_enable_option != "disable_hotkeys")
            global_hotkeys = register_windows_hotkeys(this);
#else
        if(config.main_config.hotkeys_enable_option == "enable_hotkeys")
            global_hotkeys = register_linux_hotkeys(this, GlobalHotkeysLinux::GrabType::ALL, on_region_selected != nullptr);
        else if(config.main_config.hotkeys_enable_option == "enable_hotkeys_virtual_devices")
            global_hotkeys = register_linux_hotkeys(this, GlobalHotkeysLinux::GrabType::VIRTUAL, on_region_selected != nullptr);
        else if(config.main_config.hotkeys_enable_option == "enable_hotkeys_no_grab")
            global_hotkeys = register_linux_hotkeys(this, GlobalHotkeysLinux::GrabType::NO_GRAB, on_region_selected != nullptr);
#endif

        if(config.main_config.joystick_hotkeys_enable_option == "enable_hotkeys")
            global_hotkeys_js = register_joystick_hotkeys(this);

#ifdef _WIN32
        cursor_tracker = std::make_unique<CursorTrackerWin>();
        desktop_environment = std::make_unique<DesktopEnvironmentWin>();
        supports_window_title = true;
        region_selector = std::make_unique<RegionSelectorWin>();
        clipboard = std::make_unique<ClipboardWin>();
        wayland_native_clipboard = true;
#else
        {
            const char *xdg_current_desktop = getenv("XDG_CURRENT_DESKTOP");
            const bool is_kwin = xdg_current_desktop && strstr(xdg_current_desktop, "KDE");
            const bool is_mutter = xdg_current_desktop && strstr(xdg_current_desktop, "GNOME");
            const bool is_hyprland = xdg_current_desktop && strstr(xdg_current_desktop, "Hyprland");
            const bool is_niri = xdg_current_desktop && strstr(xdg_current_desktop, "niri");
            const bool is_sway = xdg_current_desktop && strstr(xdg_current_desktop, "sway");

            if(is_hyprland && CursorTrackerHyprland::is_supported())
                cursor_tracker = std::make_unique<CursorTrackerHyprland>();
            else if(is_niri && CursorTrackerNiri::is_supported())
                cursor_tracker = std::make_unique<CursorTrackerNiri>();
            else if(is_sway && CursorTrackerSway::is_supported())
                cursor_tracker = std::make_unique<CursorTrackerSway>();
            else
                cursor_tracker = std::make_unique<CursorTrackerDrm>(wayland_dpy);

            if(is_kwin) {
                desktop_environment = std::make_unique<DesktopEnvironmentKde>(get_tool_path("gsr-kwin-helper"));
                supports_window_title = true;
            } else if(is_mutter) {
                desktop_environment = std::make_unique<DesktopEnvironmentGnome>(get_tool_path("gsr-gnome-helper"));
                supports_window_title = true;
            } else if(DesktopEnvironmentWlroots::is_supported(wayland_dpy)) {
                desktop_environment = std::make_unique<DesktopEnvironmentWlroots>(wayland_dpy);
                supports_window_title = true;
            }
        }

        if(wayland_dpy && RegionSelectorWayland::is_supported(wayland_dpy))
            region_selector = std::make_unique<RegionSelectorWayland>(wayland_dpy);

        if(wayland_dpy && ClipboardWayland::is_supported(wayland_dpy)) {
            clipboard = std::make_unique<ClipboardWayland>(wayland_dpy);
            wayland_native_clipboard = true;
        }
#endif

        if(desktop_environment)
            desktop_environment->start();
        update_led_indicator_after_settings_change();

        gsr_game_tracker_process_id = launch_gsr_game_tracker(&gsr_game_tracker_process_output_fd);
        if(gsr_game_tracker_process_id > 0) {
            set_program_pipe_nonblocking(gsr_game_tracker_process_output_fd);
            gsr_game_tracker_process_output_file = fdopen(gsr_game_tracker_process_output_fd, "r");
            if(gsr_game_tracker_process_output_file)
                gsr_game_tracker_process_output_fd = -1;
        } else {
            fprintf(stderr, "Warning: failed to launch sgsr-game-tracker. The feature to start replay when a game starts will not work\n");
        }
    }

    Overlay::~Overlay() {
        hide();
        notification_popup.hide();

        if(gpu_screen_recorder_process > 0) {
#ifdef _WIN32
            send_gsr_ipc_command("stop");
            wait_for_process_exit(gpu_screen_recorder_process, 3000);
            terminate_process(gpu_screen_recorder_process);
#else
            kill(gpu_screen_recorder_process, SIGINT);
            int status;
            if(waitpid(gpu_screen_recorder_process, &status, 0) == -1) {
                perror("waitpid failed");
                /* Ignore... */
            }
#endif
            gpu_screen_recorder_process = -1;
        }

        if(gpu_screen_recorder_screenshot_process > 0) {
            terminate_process(gpu_screen_recorder_screenshot_process);
            wait_for_process_exit(gpu_screen_recorder_screenshot_process, 1000);
            gpu_screen_recorder_screenshot_process = -1;
        }

        if(gsr_game_tracker_process_id > 0) {
            terminate_process(gsr_game_tracker_process_id);
            wait_for_process_exit(gsr_game_tracker_process_id, 1000);
            gsr_game_tracker_process_id = -1;
        }

        led_indicator.reset();
        region_selector.reset();
        desktop_environment.reset();

        close_gsr_game_tracker_output();
        close_gpu_screen_recorder_output();
        deinit_color_theme();

        // wayland_dpy is borrowed from main() — do not disconnect.
    }

    void Overlay::close_gsr_game_tracker_output() {
        if(gsr_game_tracker_process_output_file) {
            fclose(gsr_game_tracker_process_output_file);
            gsr_game_tracker_process_output_file = nullptr;
        }

        if(gsr_game_tracker_process_output_fd > 0) {
            close(gsr_game_tracker_process_output_fd);
            gsr_game_tracker_process_output_fd = -1;
        }
    }

    void Overlay::close_gpu_screen_recorder_output() {
        if(gpu_screen_recorder_process_output_file) {
            fclose(gpu_screen_recorder_process_output_file);
            gpu_screen_recorder_process_output_file = nullptr;
        }

        if(gpu_screen_recorder_process_output_fd > 0) {
            close(gpu_screen_recorder_process_output_fd);
            gpu_screen_recorder_process_output_fd = -1;
        }
    }

    // Returns the exit code, or -1 if gpu screen recorder didn't exit normally
    int Overlay::stop_gpu_screen_recorder_process() {
#ifdef _WIN32
        send_gsr_ipc_command("stop");
        int exit_code = -1;
        if(wait_for_process_exit(gpu_screen_recorder_process, 5000))
            exit_code = process_get_exit_code(gpu_screen_recorder_process);
        else
            terminate_process(gpu_screen_recorder_process);
#else
        kill(gpu_screen_recorder_process, SIGINT);

        int status = 0;
        int exit_code = -1;
        if(waitpid(gpu_screen_recorder_process, &status, 0) == -1)
            perror("waitpid failed");
        else if(WIFEXITED(status))
            exit_code = WEXITSTATUS(status);
#endif

        process_remaining_replay_recording_output();
        close_gpu_screen_recorder_output();
        return exit_code;
    }

    void Overlay::send_gsr_ipc_command(const char *command) {
#ifdef _WIN32
        if(gsr_ipc_socket_path.empty() || !command || !*command)
            return;

        const std::string cli_path = get_tool_path("sgsr-cli");

        // Split "save-replay 60" into separate argv entries for sgsr-cli.
        std::vector<std::string> command_parts;
        const char *part_start = command;
        for(const char *p = command;; ++p) {
            if(*p == ' ' || *p == '\0') {
                if(p > part_start)
                    command_parts.emplace_back(part_start, p - part_start);
                part_start = p + 1;
                if(*p == '\0')
                    break;
            }
        }

        std::vector<const char*> args;
        args.push_back(cli_path.c_str());
        args.push_back("-ipc");
        args.push_back(gsr_ipc_socket_path.c_str());
        for(const std::string &part : command_parts)
            args.push_back(part.c_str());
        args.push_back(nullptr);
        exec_program_daemonized(args.data(), false);
#else
        (void)command;
#endif
    }

    void Overlay::set_live_recording_volumes(int mic, int system, int app) {
#ifdef _WIN32
        if(gsr_ipc_socket_path.empty() || recording_status == RecordingStatus::NONE)
            return;

        const std::string cli_path = get_tool_path("sgsr-cli");
        const std::string mic_str = std::to_string(mic);
        const std::string system_str = std::to_string(system);
        const std::string app_str = std::to_string(app);
        const char *args[] = { cli_path.c_str(), "-ipc", gsr_ipc_socket_path.c_str(), "set-volumes", mic_str.c_str(), system_str.c_str(), app_str.c_str(), nullptr };
        exec_program_daemonized(args, false);
#else
        (void)mic;
        (void)system;
        (void)app;
#endif
    }

    static uint32_t key_event_to_bitmask(mgl::Event::KeyEvent key_event) {
        return ((uint32_t)key_event.key_states.alt     << (uint32_t)0)
            |  ((uint32_t)key_event.key_states.control << (uint32_t)1)
            |  ((uint32_t)key_event.key_states.shift   << (uint32_t)2)
            |  ((uint32_t)key_event.key_states.system  << (uint32_t)3);
    }

    void Overlay::process_key_bindings(mgl::Event &event) {
        if(event.type != mgl::Event::KeyReleased)
            return;

        const uint32_t event_key_bitmask = key_event_to_bitmask(event.key);
        for(const KeyBinding &key_binding : key_bindings) {
            if(event.key.code == key_binding.key_event.code && event_key_bitmask == key_event_to_bitmask(key_binding.key_event))
                key_binding.callback();
        }
    }

    void Overlay::stop_region_selection() {
        if(on_region_selected) {
            on_region_selected = nullptr;
            rebind_all_keyboard_hotkeys();
        }
    }

    void Overlay::handle_wayland_events() {
#ifdef _WIN32
        if(region_selector)
            region_selector->handle_event(nullptr);
#else
        if(!wayland_dpy)
            return;

        while(wl_display_prepare_read(wayland_dpy) != 0) {
            wl_display_dispatch_pending(wayland_dpy);
        }
        wl_display_flush(wayland_dpy);

        struct pollfd pfd = { wl_display_get_fd(wayland_dpy), POLLIN, 0 };
        if(poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLIN)) {
            wl_display_read_events(wayland_dpy);
            wl_display_dispatch_pending(wayland_dpy);
        } else {
            wl_display_cancel_read(wayland_dpy);
        }

        if(region_selector)
            region_selector->handle_event(nullptr);
#endif
    }

    void Overlay::handle_events() {
        if(led_indicator)
            led_indicator->update();

        if(global_hotkeys_ungrab_keyboard) {
            global_hotkeys_ungrab_keyboard = false;
            show_notification(
                TR("Some keyboard remapping software conflicts with GPU Screen Recorder on your system.\n"
                "Keyboards have been ungrabbed, applications will now receive the hotkeys you press.")
                , 7.0, mgl::Color(255, 255, 255), mgl::Color(255, 0, 0), NotificationType::NOTICE, nullptr, NotificationLevel::ERROR);

            config.main_config.hotkeys_enable_option = "enable_hotkeys_no_grab";
            save_config(config);
            recreate_global_hotkeys("enable_hotkeys_no_grab");
        }

        if(global_hotkeys)
            global_hotkeys->poll_events();

        if(global_hotkeys_js)
            global_hotkeys_js->poll_events();

        if(gsr::get_frame_start_time_seconds() - cursor_tracker_update_time >= cursor_tracker_update_timeout_seconds) {
            cursor_tracker_update_time = gsr::get_frame_start_time_seconds();
            if(cursor_tracker)
                cursor_tracker->update();
        }

        if(desktop_environment)
            desktop_environment->update();
        handle_wayland_events();

        if(region_selector) {
            if(region_selector->take_canceled()) {
                selected_window_target.clear();
                stop_region_selection();
            } else if(region_selector->take_selection() && on_region_selected) {
                switch(region_selector->get_selection_type()) {
                    case RegionSelector::SelectionType::NONE: {
                        break;
                    }
                    case RegionSelector::SelectionType::WINDOW: {
                        selected_window_target = region_selector->get_selected_window_target();
                        on_region_selected();
                        break;
                    }
                    case RegionSelector::SelectionType::REGION: {
                        on_region_selected();
                        break;
                    }
                }
                stop_region_selection();
            }
        }

        if(!visible || !window)
            return;

        while(window->poll_event(event)) {
            if(global_hotkeys) {
                if(!global_hotkeys->on_event(event))
                    continue;
            }
            on_event(event);
        }
    }

    void Overlay::on_event(mgl::Event &event) {
        if(!visible || !window)
            return;

        const Page *top_page = page_stack.top();
        const bool top_page_is_fullscreen = top_page && top_page->is_fullscreen();
        if(!top_page_is_fullscreen && !close_button_widget.on_event(event, *window, mgl::vec2f(0.0f, 0.0f)))
            return;

        if(!page_stack.on_event(event, *window, mgl::vec2f(0.0f, 0.0f)))
            return;

        process_key_bindings(event);
    }

    bool Overlay::draw() {
        remove_widgets_to_be_removed();

        if(reload_ui) {
            const bool reopen_settings = reopen_settings_after_reload;
            const int settings_scroll_y = pending_settings_scroll_y;
            reload_ui = false;
            reopen_settings_after_reload = false;
            pending_settings_scroll_y = 0;
            if(visible) {
                recreate_frontpage_ui_components();
                if(reopen_settings)
                    open_settings_page(settings_scroll_y);
            }
        }

        notification_popup.update();
        process_gsr_game_tracker_output();
        process_gsr_output();
        update_gsr_process_status();
        update_gsr_screenshot_process_status();
        video_editor_jobs->update();
        replay_status_update_status();

        update_gsr_game_tracker_replay_status();

        if(hide_ui) {
            hide_ui = false;
            hide();
            return false;
        }

        if(start_region_capture) {
            start_region_capture = false;
            hide();
            rebind_all_keyboard_hotkeys();
            if(!region_selector->start(RegionSelector::SelectionType::REGION, get_color_theme().tint_color)) {
                show_notification(TR("Failed to start region capture"), notification_error_timeout_seconds, mgl::Color(255, 255, 255), mgl::Color(255, 0, 0), NotificationType::NOTICE, nullptr, NotificationLevel::ERROR);
                stop_region_selection();
            }
        }

        if(start_window_capture) {
            start_window_capture = false;
            hide();
            rebind_all_keyboard_hotkeys();
            if(!region_selector->start(RegionSelector::SelectionType::WINDOW, get_color_theme().tint_color)) {
                show_notification(TR("Failed to start window capture"), notification_error_timeout_seconds, mgl::Color(255, 255, 255), mgl::Color(255, 0, 0), NotificationType::NOTICE, nullptr, NotificationLevel::ERROR);
                stop_region_selection();
            }
        }

        if(region_selector && region_selector->is_started()) {
            usleep(5 * 1000); // 5 ms
            return true;
        }

        if(!visible)
            return false;

        if(page_stack.empty()) {
            hide();
            return false;
        }

        if(!window)
            return false;

        const bool draw_ui = gsr::get_frame_start_time_seconds() - show_overlay_time >= show_overlay_timeout_seconds;

        window->clear(draw_ui ? bg_color : mgl::Color(0, 0, 0, 0));

        if(draw_ui) {
            if(screenshot_texture.is_valid()) {
                window->draw(screenshot_sprite);
                window->draw(bg_screenshot_overlay);
            }

            window->draw(top_bar_background);
            window->draw(top_bar_text);
            window->draw(logo_sprite);

            close_button_widget.draw(*window, mgl::vec2f(0.0f, 0.0f));
            if(get_active_ui_timers() != shown_ui_timers || ui_timers_update_clock.get_elapsed_time_seconds() >= ui_timers_update_interval_seconds)
                update_ui_timers();
            page_stack.draw(*window, mgl::vec2f(0.0f, 0.0f));
            draw_tooltip(*window);

            if(!drawn_first_frame) {
                drawn_first_frame = true;
                mgl::Event event;
                event.type = mgl::Event::MouseMoved;
                event.mouse_move.x = window->get_mouse_position().x;
                event.mouse_move.y = window->get_mouse_position().y;
                on_event(event);
            }
        }

        window->display();

        return true;
    }

    void Overlay::show() {
        if(visible)
            return;

        AudioMeterManager::get_instance().set_active(true);

        if(region_selector && region_selector->is_started())
            return;

        drawn_first_frame = false;
        window.reset();
        window = std::make_unique<mgl::Window>();
        deinit_theme();

        const std::vector<Monitor> monitors = get_monitors_wayland(wayland_dpy);
        if(monitors.empty()) {
            fprintf(stderr, "gsr warning: no monitors found, not showing overlay\n");
            window.reset();
            return;
        }

        std::optional<CursorInfo> cursor_info;
        if(cursor_tracker) {
            cursor_tracker->update();
            cursor_info = cursor_tracker->get_latest_cursor_info();
        }

        const Monitor *focused_monitor = nullptr;
        if(cursor_info) {
            focused_monitor = find_monitor_by_name(monitors, cursor_info->monitor_name);
            if(!focused_monitor)
                focused_monitor = find_monitor_at_position(monitors, cursor_info->position);
        }
        if(!focused_monitor)
            focused_monitor = &monitors.front();

        window_pos = focused_monitor->position;
        window_size = focused_monitor->size;

        mgl::Window::CreateParams window_create_params;
#ifdef _WIN32
        window_create_params.size = window_size;
#else
        window_create_params.size = mgl::vec2i(0, 0);
#endif
        window_create_params.position = focused_monitor->position + focused_monitor->size / 2 - window_size / 2;
        window_create_params.hidden = true;
        window_create_params.override_redirect = true;
        window_create_params.background_color = mgl::Color(0, 0, 0, 0);
        window_create_params.support_alpha = true;
        window_create_params.hide_decorations = true;
        window_create_params.window_type = MGL_WINDOW_TYPE_OVERLAY;
#ifndef _WIN32
        window_create_params.layer_shell_options.keyboard_interactivity = MGL_LAYER_SHELL_KEYBOARD_INTERACTIVITY_EXCLUSIVE;
        window_create_params.layer_shell_options.exclusive_zone = -1;
        window_create_params.graphics_api = MGL_GRAPHICS_API_EGL;
#endif
        window_create_params.class_name = "sgsr-ui";

        if(!window->create("gsr ui", window_create_params)) {
            fprintf(stderr, "error: failed to create window\n");
            window.reset();
            return;
        }

        window_pos = focused_monitor->position;
        window_size = window->get_size();
        if(!init_theme(config, resources_path)) {
            fprintf(stderr, "Error: failed to load theme\n");
            window.reset();
            return;
        }
        get_theme().set_window_size(window_size);

        if(cursor_info) {
            mgl_window *win = window->internal_window();
            win->cursor_position.x = cursor_info->position.x - window_pos.x;
            win->cursor_position.y = cursor_info->position.y - window_pos.y;
        }

        visible = true;
        recreate_frontpage_ui_components();

        window->set_fullscreen(true);
        window->set_visible(true);

        show_overlay_timeout_seconds = 0.0;
        show_overlay_time = gsr::get_frame_start_time_seconds();

        draw();
    }

    void Overlay::recreate_global_hotkeys(std::string_view hotkey_option) {
        global_hotkeys.reset();
#ifdef _WIN32
        if(hotkey_option != "disable_hotkeys")
            global_hotkeys = register_windows_hotkeys(this);
#else
        if(hotkey_option == "enable_hotkeys")
            global_hotkeys = register_linux_hotkeys(this, GlobalHotkeysLinux::GrabType::ALL, on_region_selected != nullptr);
        else if(hotkey_option == "enable_hotkeys_virtual_devices")
            global_hotkeys = register_linux_hotkeys(this, GlobalHotkeysLinux::GrabType::VIRTUAL, on_region_selected != nullptr);
        else if(hotkey_option == "enable_hotkeys_no_grab")
            global_hotkeys = register_linux_hotkeys(this, GlobalHotkeysLinux::GrabType::NO_GRAB, on_region_selected != nullptr);
#endif
    }

    void Overlay::update_led_indicator_after_settings_change() {
        if(config.record_config.record_options.use_led_indicator || config.replay_config.record_options.use_led_indicator || config.streaming_config.record_options.use_led_indicator || config.screenshot_config.use_led_indicator) {
            if(!led_indicator)
                led_indicator = std::make_unique<LedIndicator>();
        } else {
            led_indicator.reset();
        }
    }

    static const char* get_first_usable_hardware_video_codec_name(const GsrInfo &gsr_info) {
        if(gsr_info.supported_video_codecs.h264)
            return "h264";
        else if(gsr_info.supported_video_codecs.hevc)
            return "hevc";
        else if(gsr_info.supported_video_codecs.av1)
            return "av1";
        else if(gsr_info.supported_video_codecs.vp8)
            return "vp8";
        else if(gsr_info.supported_video_codecs.vp9)
            return "vp9";
        return nullptr;
    }

    static std::unique_ptr<Widget> create_cpu_encoding_warning(const GsrInfo &gsr_info) {
        auto list = std::make_unique<List>(List::Orientation::HORIZONTAL);
        list->set_spacing(0.005f);
        list->set_visible(get_first_usable_hardware_video_codec_name(gsr_info) == nullptr);

        const int font_character_size = 2.0f*mgl::Text::get_font_size_from_font_description(get_theme().body_font_desc.c_str());
        list->add_widget(std::make_unique<Image>(&get_theme().warning_texture, mgl::vec2f(font_character_size, font_character_size), Image::ScaleBehavior::SCALE));
        auto label = std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Only CPU encoding is available on your system. Either your system doesn't support GPU encoding or you haven't installed the proper video encoding drivers. If you're using the flatpak version of this software on NVIDIA then try running \"flatpak update\" and then reboot your computer."), get_color_theme().text_color);
        label->set_wrap_width(label->get_font_size() * 55);
        list->add_widget(std::move(label));

        return list;
    }

    static std::unique_ptr<Button> create_front_page_side_button(int size, mgl::Texture *icon, float icon_padding_scale, std::function<void()> on_click) {
        auto button = std::make_unique<Button>(get_theme().title_font_desc.c_str(), "", mgl::vec2f(size, size), mgl::Color(0, 0, 0, 180));
        button->set_bg_hover_color(mgl::Color(0, 0, 0, 255));
        button->set_icon(icon);
        button->set_icon_padding_scale(icon_padding_scale);
        button->on_click = std::move(on_click);
        return button;
    }

    void Overlay::recreate_frontpage_ui_components() {
        bg_screenshot_overlay = mgl::Rectangle(mgl::vec2f(get_theme().window_width, get_theme().window_height));
        top_bar_background = mgl::Rectangle(mgl::vec2f(get_theme().window_width, get_theme().window_height*0.06f).floor());
        top_bar_text = mgl::Text("GPU Screen Recorder", get_theme().top_bar_font_desc.c_str());
        logo_sprite = mgl::Sprite(&get_theme().logo_texture);
        close_button_widget.set_size(mgl::vec2f(top_bar_background.get_size().y * 0.35f, top_bar_background.get_size().y * 0.35f).floor());

        bg_screenshot_overlay.set_color(bg_color);
        top_bar_background.set_color(mgl::Color(0, 0, 0, 180));
        //top_bar_text.set_color(get_color_theme().tint_color);
        top_bar_text.set_position((top_bar_background.get_position() + top_bar_background.get_size()*0.5f - top_bar_text.get_bounds().size*0.5f).floor());

        logo_sprite.set_height((int)(top_bar_background.get_size().y * 0.65f));
        logo_sprite.set_position(mgl::vec2f(
            (top_bar_background.get_size().y - logo_sprite.get_size().y) * 0.5f,
            top_bar_background.get_size().y * 0.5f - logo_sprite.get_size().y * 0.5f
        ).floor());

        close_button_widget.set_position(mgl::vec2f(get_theme().window_width - close_button_widget.get_size().x - logo_sprite.get_position().x, top_bar_background.get_size().y * 0.5f - close_button_widget.get_size().y * 0.5f).floor());

        while(!page_stack.empty()) {
            page_stack.pop();
        }

        auto front_page = std::make_unique<StaticPage>(window_size.to_vec2f());
        StaticPage *front_page_ptr = front_page.get();
        page_stack.push(std::move(front_page));

        const int button_height = window_size.y / 5.0f;
        const int button_width = button_height;

        auto main_buttons_list = std::make_unique<List>(List::Orientation::HORIZONTAL);
        List * main_buttons_list_ptr = main_buttons_list.get();
        const float main_buttons_spacing_scale = config.main_config.rounded_corners ? 0.004f : 0.0f;
        main_buttons_list->set_spacing(main_buttons_spacing_scale);
        {
            auto button = std::make_unique<DropdownButton>(get_theme().title_font_desc.c_str(), get_theme().body_font_desc.c_str(), TR("Instant Replay"), TR("Off"), &get_theme().replay_button_texture,
                mgl::vec2f(button_width, button_height));
            replay_dropdown_button_ptr = button.get();
            button->add_item(TR("Turn on"), "start", config.replay_config.start_stop_hotkey.to_string(false, false));
            button->add_item(TR("Save"), "save", config.replay_config.save_hotkey.to_string(false, false));
            button->add_item(TR("Settings"), "settings");
            button->set_item_icon("start", &get_theme().play_texture);
            button->set_item_icon("save", &get_theme().save_texture);
            button->set_item_icon("settings", &get_theme().settings_extra_small_texture);
            button->on_click = [this](const std::string &id) {
                if(id == "settings") {
                    open_replay_settings_page();
                } else if(id == "save") {
                    on_press_save_replay();
                } else if(id == "start") {
                    on_press_start_replay(false, false, true);
                }
            };
            button->set_item_enabled("save", false);
            main_buttons_list->add_widget(std::move(button));
        }
        {
            auto button = std::make_unique<DropdownButton>(get_theme().title_font_desc.c_str(), get_theme().body_font_desc.c_str(), TR("Record"), TR("Not recording"), &get_theme().record_button_texture,
                mgl::vec2f(button_width, button_height));
            record_dropdown_button_ptr = button.get();
            button->add_item(TR("Start"), "start", config.record_config.start_stop_hotkey.to_string(false, false));
            button->add_item(TR("Pause"), "pause", config.record_config.pause_unpause_hotkey.to_string(false, false));
            button->add_item(TR("Settings"), "settings");
            button->set_item_icon("start", &get_theme().play_texture);
            button->set_item_icon("pause", &get_theme().pause_texture);
            button->set_item_icon("settings", &get_theme().settings_extra_small_texture);
            button->on_click = [this](const std::string &id) {
                if(id == "settings") {
                    open_record_settings_page();
                } else if(id == "pause") {
                    toggle_pause();
                } else if(id == "start") {
                    on_press_start_record(false, RecordForceType::NONE);
                }
            };
            button->set_item_enabled("pause", false);
            main_buttons_list->add_widget(std::move(button));
        }
        {
            auto button = std::make_unique<DropdownButton>(get_theme().title_font_desc.c_str(), get_theme().body_font_desc.c_str(), TR("Livestream"), TR("Not streaming"), &get_theme().stream_button_texture,
                mgl::vec2f(button_width, button_height));
            stream_dropdown_button_ptr = button.get();
            button->add_item(TR("Start"), "start", config.streaming_config.start_stop_hotkey.to_string(false, false));
            button->add_item(TR("Settings"), "settings");
            button->set_item_icon("start", &get_theme().play_texture);
            button->set_item_icon("settings", &get_theme().settings_extra_small_texture);
            button->on_click = [this](const std::string &id) {
                if(id == "settings") {
                    open_stream_settings_page();
                } else if(id == "start") {
                    on_press_start_stream(false);
                }
            };
            main_buttons_list->add_widget(std::move(button));
        }

        const mgl::vec2f main_buttons_list_size = main_buttons_list->get_size();
        main_buttons_list->set_position((mgl::vec2f(window_size.x * 0.5f, window_size.y * 0.25f) - main_buttons_list_size * 0.5f).floor());
        front_page_ptr->add_widget(std::move(main_buttons_list));

        {
            const int num_side_buttons = 3;
            const mgl::vec2f main_buttons_size = main_buttons_list_ptr->get_size();
            const float side_buttons_spacing = floor(main_buttons_spacing_scale * get_theme().window_height);
            const int side_button_size = (main_buttons_size.y - side_buttons_spacing * (num_side_buttons - 1)) / num_side_buttons;

            auto side_buttons_list = std::make_unique<List>(List::Orientation::VERTICAL);
            side_buttons_list->set_spacing(main_buttons_spacing_scale);
            side_buttons_list->add_widget(create_front_page_side_button(side_button_size, &get_theme().video_editor_small_texture, 1.2f, [this]() {
                open_recorded_videos_page();
            }));
            side_buttons_list->add_widget(create_front_page_side_button(side_button_size, &get_theme().screenshot_texture, 1.2f, [this]() {
                open_screenshot_settings_page();
            }));
            side_buttons_list->add_widget(create_front_page_side_button(side_button_size, &get_theme().settings_small_texture, 1.0f, [this]() {
                open_settings_page();
            }));

            const mgl::vec2f side_buttons_list_size = side_buttons_list->get_size();
            const mgl::vec2f main_buttons_top_right = main_buttons_list_ptr->get_position() + mgl::vec2f(main_buttons_size.x, 0.0f);
            side_buttons_list->set_position((main_buttons_top_right + mgl::vec2f(side_button_size * 0.333f, (main_buttons_size.y - side_buttons_list_size.y) * 0.5f)).floor());
            front_page_ptr->add_widget(std::move(side_buttons_list));
        }

        close_button_widget.draw_handler = [&](mgl::Window &window, mgl::vec2f pos, mgl::vec2f size) {
            const int border_size = std::max(1.0f, 0.0015f * get_theme().window_height);
            const float padding_size = std::max(1.0f, 0.003f * get_theme().window_height);
            const mgl::vec2f padding(padding_size, padding_size);
            if(mgl::FloatRect(pos, size).contains(window.get_mouse_position().to_vec2f()))
                draw_rectangle_outline(window, pos.floor(), size.floor(), get_color_theme().tint_color, border_size);

            mgl::Sprite close_sprite(&get_theme().close_texture);
            close_sprite.set_position(pos + padding);
            close_sprite.set_size(size - padding * 2.0f);
            window.draw(close_sprite);
        };

        close_button_widget.event_handler = [&](mgl::Event &event, mgl::Window&, mgl::vec2f pos, mgl::vec2f size) {
            if(event.type == mgl::Event::MouseButtonPressed && event.mouse_button.button == mgl::Mouse::Left) {
                close_button_pressed_inside = mgl::FloatRect(pos, size).contains(mgl::vec2f(event.mouse_button.x, event.mouse_button.y));
            } else if(event.type == mgl::Event::MouseButtonReleased && event.mouse_button.button == mgl::Mouse::Left && close_button_pressed_inside) {
                if(mgl::FloatRect(pos, size).contains(mgl::vec2f(event.mouse_button.x, event.mouse_button.y))) {
                    while(!page_stack.empty()) {
                        page_stack.pop();
                    }
                    return false;
                }
            }
            return true;
        };

        auto cpu_encoding_warning_widget = create_cpu_encoding_warning(gsr_info);
        const auto cpu_encoding_warning_size = cpu_encoding_warning_widget->get_size();
        cpu_encoding_warning_widget->set_position(mgl::vec2f(window_size.x * 0.5f - cpu_encoding_warning_size.x * 0.5f, window_size.y - cpu_encoding_warning_size.y - 2.0f*mgl::Text::get_font_size_from_font_description(get_theme().body_font_desc.c_str())).floor());
        front_page_ptr->add_widget(std::move(cpu_encoding_warning_widget));

        if(gpu_screen_recorder_process > 0) {
            switch(recording_status) {
                case RecordingStatus::NONE:
                    break;
                case RecordingStatus::REPLAY:
                    update_ui_replay_started();
                    break;
                case RecordingStatus::RECORD:
                    update_ui_recording_started();
                    break;
                case RecordingStatus::STREAM:
                    update_ui_streaming_started();
                    break;
            }
        }

        if(paused)
            update_ui_recording_paused();

        if(replay_recording)
            update_ui_recording_started();

        update_ui_timers();
    }

    void Overlay::open_replay_settings_page() {
        auto replay_settings_page = std::make_unique<SettingsPage>(SettingsPage::Type::REPLAY, &gsr_info, config, &page_stack, supports_window_title);
        replay_settings_page->on_config_changed = [this]() {
            replay_startup_mode = replay_startup_string_to_type(config.replay_config.turn_on_replay_automatically_mode.c_str());
            if(replay_dropdown_button_ptr) {
                replay_dropdown_button_ptr->set_item_label("save", TR("Save"));
            }
            if(recording_status == RecordingStatus::REPLAY)
                show_notification(TR("Replay settings have been modified. You may need to restart replay to apply the changes."), notification_timeout_seconds, mgl::Color(255, 255, 255), get_color_theme().tint_color, NotificationType::REPLAY);
            else
                show_notification(TR("Video settings saved. Changes apply when recording, Instant Replay or streaming starts again."), short_notification_timeout_seconds, mgl::Color(255, 255, 255), get_color_theme().tint_color, NotificationType::REPLAY);
        };
        replay_settings_page->on_reset_portal_selection = [this]() {
            reset_portal_selection();
        };
        replay_settings_page->on_live_volumes_changed = [this](int mic, int system, int app) {
            set_live_recording_volumes(mic, system, app);
        };
        page_stack.push(std::move(replay_settings_page));
    }

    void Overlay::open_record_settings_page() {
        auto record_settings_page = std::make_unique<SettingsPage>(SettingsPage::Type::RECORD, &gsr_info, config, &page_stack, supports_window_title);
        record_settings_page->on_config_changed = [this]() {
            if(recording_status == RecordingStatus::RECORD)
                show_notification(TR("Recording settings have been modified. You may need to restart recording to apply the changes."), notification_timeout_seconds, mgl::Color(255, 255, 255), get_color_theme().tint_color, NotificationType::RECORD);
            else
                show_notification(TR("Video settings saved. Changes apply when recording, Instant Replay or streaming starts again."), short_notification_timeout_seconds, mgl::Color(255, 255, 255), get_color_theme().tint_color, NotificationType::RECORD);

            update_led_indicator_after_settings_change();
        };
        record_settings_page->on_reset_portal_selection = [this]() {
            reset_portal_selection();
        };
        record_settings_page->on_live_volumes_changed = [this](int mic, int system, int app) {
            set_live_recording_volumes(mic, system, app);
        };
        page_stack.push(std::move(record_settings_page));
    }

    void Overlay::open_stream_settings_page() {
        auto stream_settings_page = std::make_unique<SettingsPage>(SettingsPage::Type::STREAM, &gsr_info, config, &page_stack, supports_window_title);
        stream_settings_page->on_config_changed = [this]() {
            if(recording_status == RecordingStatus::STREAM)
                show_notification(TR("Streaming settings have been modified. You may need to restart streaming to apply the changes."), notification_timeout_seconds, mgl::Color(255, 255, 255), get_color_theme().tint_color, NotificationType::STREAM);
            else
                show_notification(TR("Video settings saved. Changes apply when recording, Instant Replay or streaming starts again."), short_notification_timeout_seconds, mgl::Color(255, 255, 255), get_color_theme().tint_color, NotificationType::STREAM);

            update_led_indicator_after_settings_change();
        };
        stream_settings_page->on_reset_portal_selection = [this]() {
            reset_portal_selection();
        };
        stream_settings_page->on_live_volumes_changed = [this](int mic, int system, int app) {
            set_live_recording_volumes(mic, system, app);
        };
        page_stack.push(std::move(stream_settings_page));
    }

    void Overlay::open_screenshot_settings_page() {
        const bool properly_supports_clipboard_image = wayland_native_clipboard;
        auto screenshot_settings_page = std::make_unique<ScreenshotSettingsPage>(&gsr_info, config, &page_stack, supports_window_title, properly_supports_clipboard_image);
        screenshot_settings_page->on_config_changed = [this]() {
            update_led_indicator_after_settings_change();
        };
        screenshot_settings_page->on_reset_portal_selection = [this]() {
            reset_portal_selection();
        };
        page_stack.push(std::move(screenshot_settings_page));
    }

    VideoPlayerContext Overlay::get_video_player_context() {
        VideoPlayerContext context;
        context.program_path = get_tool_path("gsr-video-player");
#ifndef _WIN32
        context.egl_display = mgl_window_get_egl_display(window->internal_window());
        context.egl_funcs = egl_funcs;
#endif
        return context;
    }

    VideoEditorContext Overlay::get_video_editor_context() {
        VideoEditorContext context;
        context.video_player = get_video_player_context();
        context.thumbnailer_program_path = get_tool_path("gsr-video-thumbnailer");
        context.config = &config;
        context.gsr_info = &gsr_info;
        context.editor_jobs = video_editor_jobs.get();
        context.hide_overlay = [this]() {
            hide_next_frame();
        };
        context.show_error = [this](const char *message) {
            show_notification(message, notification_error_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), NotificationType::VIDEO_EDITOR, nullptr, NotificationLevel::ERROR);
        };
        return context;
    }

    std::string Overlay::get_tool_path(const char *tool_name) const {
#ifdef _WIN32
        std::string tools_path = get_runtime_tools_path();
        if(tools_path.empty())
            tools_path = get_executable_directory();

        std::string exe_name = tool_name;
        if(exe_name.size() < 4 || _stricmp(exe_name.c_str() + exe_name.size() - 4, ".exe") != 0)
            exe_name += ".exe";

        const std::string candidates[] = {
            tools_path + "/" + exe_name,
            get_executable_directory() + "/" + exe_name,
            get_executable_directory() + "/../libexec/sgsr-ui/" + exe_name,
        };
        for(const std::string &candidate : candidates) {
            std::error_code ec;
            if(std::filesystem::exists(candidate, ec))
                return candidate;
        }
        return candidates[0];
#else
        return std::string(GSR_UI_TOOLS_PATH "/") + tool_name;
#endif
    }

    void Overlay::open_recorded_videos_page() {
        auto recorded_videos_page = std::make_unique<RecordedVideosPage>(&page_stack, get_video_editor_context());
        page_stack.push(std::move(recorded_videos_page));
    }

    void Overlay::on_video_edit_finished(const VideoEditorFinishedJob &finished_job) {
        if(finished_job.success) {
            add_recorded_video(RecordedVideoType::EDIT, finished_job.output_filepath, finished_job.game_title, get_tool_path("gsr-video-metadata"));
            show_notification(TR("Finished rendering the edited video"), notification_timeout_seconds, mgl::Color(255, 255, 255), get_color_theme().tint_color, NotificationType::VIDEO_EDITOR);
        } else {
            fprintf(stderr, "gsr-ui error: failed to render the edited video %s\n", finished_job.output_filepath.c_str());
            show_notification(TR("Failed to render the edited video"), notification_error_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), NotificationType::VIDEO_EDITOR, nullptr, NotificationLevel::ERROR);
        }
    }

    void Overlay::reset_portal_selection() {
        remove_portal_restore_token();
        show_notification(TR("Portal selection reset. The portal will ask what you want to record the next time you use it."), 5.0, mgl::Color(255, 255, 255), get_color_theme().tint_color, NotificationType::NOTICE, nullptr, NotificationLevel::ERROR);
    }

    void Overlay::open_settings_page(int scroll_y) {
        auto settings_page = std::make_unique<GlobalSettingsPage>(this, &gsr_info, config, &page_stack);
        settings_page->set_scroll_y(scroll_y);

        settings_page->on_startup_changed = [this](bool enable, int exit_status) {
            if(exit_status == 0)
                return;

            if(exit_status == 67) {
                const bool is_flatpak = getenv("FLATPAK_ID") != nullptr;
                const char *startup_command = is_flatpak ? "flatpak run com.sourisgsr.recorder sgsr-ui" : "sgsr-ui launch-daemon";
                show_notification(
                    TRF("To enable autorun: install and configure 'dex' (recommended), or manually add '%s' to your desktop autostart entries.", startup_command).c_str(),
                    10.0,
                    mgl::Color(255, 255, 255),
                    mgl::Color(255, 0, 0),
                    NotificationType::NOTICE,
                    nullptr,
                    NotificationLevel::ERROR
                );
                return;
            }

            if(enable)
                show_notification(TR("Failed to add GPU Screen Recorder to system startup"), notification_timeout_seconds, mgl::Color(255, 255, 255), mgl::Color(255, 0, 0), NotificationType::NOTICE, nullptr, NotificationLevel::ERROR);
            else
                show_notification(TR("Failed to remove GPU Screen Recorder from system startup"), notification_timeout_seconds, mgl::Color(255, 255, 255), mgl::Color(255, 0, 0), NotificationType::NOTICE, nullptr, NotificationLevel::ERROR);
        };

        settings_page->on_click_exit_program_button = [this](std::string_view reason) {
            exit(reason);
        };

        settings_page->on_keyboard_hotkey_changed = [this](std::string_view hotkey_option) {
            recreate_global_hotkeys(hotkey_option);
        };

        settings_page->on_joystick_hotkey_changed = [this](std::string_view hotkey_option) {
            recreate_joystick_hotkeys(hotkey_option);
        };

        settings_page->on_page_closed = [this]() {
            replay_dropdown_button_ptr->set_item_description("start", config.replay_config.start_stop_hotkey.to_string(false, false));
            replay_dropdown_button_ptr->set_item_description("save", config.replay_config.save_hotkey.to_string(false, false));

            record_dropdown_button_ptr->set_item_description("start", config.record_config.start_stop_hotkey.to_string(false, false));
            record_dropdown_button_ptr->set_item_description("pause", config.record_config.pause_unpause_hotkey.to_string(false, false));

            stream_dropdown_button_ptr->set_item_description("start", config.streaming_config.start_stop_hotkey.to_string(false, false));
        };

        settings_page->on_ui_reload_required = [this](int scroll_y) {
            pending_settings_scroll_y = scroll_y;
            reload_ui = true;
            reopen_settings_after_reload = true;
        };

        page_stack.push(std::move(settings_page));
    }

    void Overlay::hide() {
        if(!visible)
            return;

        AudioMeterManager::get_instance().set_active(false);

        hide_ui = false;
        reload_ui = false;
        reopen_settings_after_reload = false;
        pending_settings_scroll_y = 0;

        while(!page_stack.empty()) {
            page_stack.pop();
        }
        remove_widgets_to_be_removed();

        screenshot_texture.clear();
        screenshot_sprite.set_texture(nullptr);

        visible = false;
        drawn_first_frame = false;
        start_region_capture = false;
        start_window_capture = false;

        if(window) {
            if(show_overlay_timeout_seconds > 0.0001) {
                window->clear(mgl::Color(0, 0, 0, 0));
                window->display();

                mgl_context *context = mgl_get_context();
                context->gl.glFlush();
                context->gl.glFinish();
                usleep(50 * 1000); // EGL doesn't do an immediate flush for some reason
            }

            window->set_visible(false);
            window.reset();
        }

        deinit_theme();
#ifdef __GLIBC__
        malloc_trim(0);
#endif
    }

    void Overlay::hide_next_frame() {
        hide_ui = true;
    }

    void Overlay::toggle_show() {
        if(visible) {
            //hide();
            // We dont want to hide immediately because hide is called in mgl event callback, in which it destroys the mgl window.
            // Instead remove all pages and wait until next iteration to close the UI (which happens when there are no pages to render).
            while(!page_stack.empty()) {
                page_stack.pop();
            }
        } else {
            show();
        }
    }

    void Overlay::toggle_record(RecordForceType force_type) {
        on_press_start_record(false, force_type);
    }

    bool Overlay::is_recording() const {
        switch(recording_status) {
            case RecordingStatus::NONE:
                return false;
            case RecordingStatus::RECORD:
                return true;
            case RecordingStatus::REPLAY:
            case RecordingStatus::STREAM:
                return replay_recording;
        }
        return false;
    }

    void Overlay::start_record() {
        if(!is_recording())
            toggle_record(RecordForceType::NONE);
    }

    void Overlay::stop_record() {
        if(is_recording())
            toggle_record(RecordForceType::NONE);
    }

    void Overlay::toggle_pause() {
        if(recording_status != RecordingStatus::RECORD || gpu_screen_recorder_process <= 0)
            return;

#ifdef _WIN32
        send_gsr_ipc_command("toggle-pause");
#else
        kill(gpu_screen_recorder_process, SIGUSR2);
#endif
        paused = !paused;

        if(paused) {
            paused_clock.restart();
            update_ui_recording_paused();
            if(config.record_config.record_options.show_notifications)
                show_notification(TR("Recording has been paused"), notification_timeout_seconds, mgl::Color(255, 255, 255), get_color_theme().tint_color, NotificationType::RECORD);
        } else {
            paused_total_time_seconds += paused_clock.get_elapsed_time_seconds();
            update_ui_recording_unpaused();
            if(config.record_config.record_options.show_notifications)
                show_notification(TR("Recording has been unpaused"), notification_timeout_seconds, mgl::Color(255, 255, 255), get_color_theme().tint_color, NotificationType::RECORD);
        }

        if(led_indicator && config.record_config.record_options.use_led_indicator)
            led_indicator->blink();
    }

    void Overlay::update_upause_status() {
        paused = false;
        paused_clock.restart();
        paused_total_time_seconds = 0.0;
    }

    void Overlay::toggle_stream() {
        on_press_start_stream(false);
    }

    void Overlay::start_stream() {
        if(recording_status != RecordingStatus::STREAM)
            toggle_stream();
    }

    void Overlay::stop_stream() {
        if(recording_status == RecordingStatus::STREAM)
            toggle_stream();
    }

    void Overlay::toggle_replay() {
        on_press_start_replay(false, false, true);
    }

    void Overlay::start_replay() {
        if(recording_status != RecordingStatus::REPLAY)
            toggle_replay();
    }

    void Overlay::stop_replay() {
        if(recording_status == RecordingStatus::REPLAY)
            toggle_replay();
    }

    void Overlay::save_replay() {
        on_press_save_replay();
    }

    void Overlay::save_replay_custom() {
        on_press_save_replay_custom();
    }

    void Overlay::save_replay_1_min() {
        on_press_save_replay_1_min_replay();
    }

    void Overlay::save_replay_10_min() {
        on_press_save_replay_10_min_replay();
    }

    void Overlay::take_screenshot() {
        on_press_take_screenshot(false, ScreenshotForceType::NONE);
    }

    void Overlay::take_screenshot_region() {
        on_press_take_screenshot(false, ScreenshotForceType::REGION);
    }

    void Overlay::take_screenshot_window() {
        on_press_take_screenshot(false, ScreenshotForceType::WINDOW);
    }

    const char* Overlay::notification_type_to_string(NotificationType notification_type) {
        switch(notification_type) {
            case NotificationType::NONE:         return nullptr;
            case NotificationType::RECORD:       return "record";
            case NotificationType::REPLAY:       return "replay";
            case NotificationType::STREAM:       return "stream";
            case NotificationType::SCREENSHOT:   return "screenshot";
            case NotificationType::NOTICE:       return gsr_icon_path.c_str();
            case NotificationType::VIDEO_EDITOR: return video_editor_icon_path.c_str();
        }
        return nullptr;
    }

    static void truncate_string(std::string &str, int max_length) {
        int index = 0;
        size_t byte_index = 0;

        while(index < max_length && byte_index < str.size()) {
            uint32_t codepoint = 0;
            size_t codepoint_length = 0;
            mgl::utf8_decode((const unsigned char*)str.c_str() + byte_index, str.size() - byte_index, &codepoint, &codepoint_length);
            if(codepoint_length == 0)
                codepoint_length = 1;

            index += 1;
            byte_index += codepoint_length;
        }

        if(byte_index < str.size()) {
            str.erase(byte_index);
            str += "...";
        }
    }

    static const size_t max_game_name_size_bytes = 200;

    static void truncate_string_bytes(std::string &str, size_t max_size_bytes) {
        if(str.size() <= max_size_bytes)
            return;

        size_t byte_index = 0;
        while(byte_index < str.size()) {
            uint32_t codepoint = 0;
            size_t codepoint_length = 0;
            mgl::utf8_decode((const unsigned char*)str.c_str() + byte_index, str.size() - byte_index, &codepoint, &codepoint_length);
            if(codepoint_length == 0)
                codepoint_length = 1;

            if(byte_index + codepoint_length > max_size_bytes)
                break;

            byte_index += codepoint_length;
        }

        str.erase(byte_index);
    }

    static bool is_hex_num(char c) {
        return (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f') || (c >= '0' && c <= '9');
    }

    static bool contains_non_hex_number(const char *str) {
        bool hex_start = false;
        size_t len = strlen(str);
        if(len >= 2 && memcmp(str, "0x", 2) == 0) {
            str += 2;
            len -= 2;
            hex_start = true;
        }

        bool is_hex = false;
        for(size_t i = 0; i < len; ++i) {
            char c = str[i];
            if(c == '\0')
                return false;
            if(!is_hex_num(c))
                return true;
            if((c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f'))
                is_hex = true;
        }

        return is_hex && !hex_start;
    }

    static bool is_number(const char *str) {
        const char *p = str;
        while(*p) {
            char c = *p;
            if(c < '0' || c > '9')
                return false;
            ++p;
        }
        return true;
    }

    static bool is_capture_target_monitor(const char *capture_target) {
        return strcmp(capture_target, "window") != 0 && strcmp(capture_target, "focused") != 0 && strcmp(capture_target, "region") != 0 && strcmp(capture_target, "portal") != 0 && contains_non_hex_number(capture_target);
    }

    static std::string capture_target_get_notification_name(const char *capture_target, bool save) {
        std::string result;
#ifdef _WIN32
        if(starts_with(capture_target, "window:")) {
            return save ? TR("window") : TRF("window %s", capture_target + 7);
        }
        if(starts_with(capture_target, "monitor:")) {
            return TR("this monitor");
        }
#endif
        if(is_capture_target_monitor(capture_target)) {
            result = TR("this monitor");
        } else if(is_number(capture_target)) {
            result = save ? TR("window") : TRF("window %s", capture_target);
        } else {
            result = TR(capture_target);
        }
        return result;
    }

    static std::string get_valid_monitor_wayland(const std::string &target_monitor_name, const std::vector<Monitor> &monitors) {
        const Monitor *monitor = find_monitor_by_name(monitors, target_monitor_name);
        return monitor ? monitor->name : "";
    }

    static std::string get_focused_monitor_by_cursor(CursorTracker *cursor_tracker) {
        std::optional<CursorInfo> cursor_info;
        if(cursor_tracker) {
            cursor_tracker->update();
            cursor_info = cursor_tracker->get_latest_cursor_info();
        }

        if(cursor_info)
            return std::move(cursor_info->monitor_name);
        return "";
    }

    void Overlay::show_notification(const char *str, double timeout_seconds, mgl::Color icon_color, mgl::Color bg_color, NotificationType notification_type, const char *capture_target, NotificationLevel notification_level) {
        if(notification_level != NotificationLevel::ERROR)
            timeout_seconds *= notification_duration_multiplier;

        NotificationPopupOptions opts;
        opts.message = str ? str : "";
        opts.icon_color = icon_color;
        opts.accent_color = bg_color;
        opts.timeout_seconds = timeout_seconds;
        opts.rounded_corners = config.main_config.rounded_corners;

        switch(notification_type) {
            case NotificationType::NONE:
                break;
            case NotificationType::RECORD:
                opts.title = TR("Recording");
                opts.icon_path = resources_path + "images/record_icon.png";
                opts.tint_icon = true;
                break;
            case NotificationType::REPLAY:
                opts.title = TR("Instant Replay");
                opts.icon_path = resources_path + "images/replay_icon.png";
                opts.tint_icon = true;
                break;
            case NotificationType::STREAM:
                opts.title = TR("Livestream");
                opts.icon_path = resources_path + "images/stream_icon.png";
                opts.tint_icon = true;
                break;
            case NotificationType::SCREENSHOT:
                opts.title = TR("Screenshot");
                opts.icon_path = resources_path + "images/screenshot.png";
                opts.tint_icon = true;
                break;
            case NotificationType::NOTICE:
                opts.title = "SourisGSR";
                opts.icon_path = gsr_icon_path;
                opts.tint_icon = false;
                break;
            case NotificationType::VIDEO_EDITOR:
                opts.title = TR("Video Editor");
                opts.icon_path = resources_path + "images/video_editor_icon.png";
                opts.tint_icon = true;
                break;
        }

        const auto monitors = get_monitors_wayland(wayland_dpy);
        std::string monitor_name;
        if(capture_target && is_capture_target_monitor(capture_target))
            monitor_name = capture_target;
        else
            monitor_name = get_focused_monitor_by_cursor(cursor_tracker.get());

        monitor_name = get_valid_monitor_wayland(monitor_name, monitors);
        if(!monitor_name.empty())
            opts.monitor_name = std::move(monitor_name);
        else if(!monitors.empty())
            opts.monitor_name = monitors.front().name;

        notification_popup.show(opts);
    }

    bool Overlay::is_open() const {
        return visible;
    }

    bool Overlay::is_notification_visible() const {
        return notification_popup.is_visible();
    }

    RecordingStatus Overlay::get_recording_status() const {
        return recording_status;
    }

    bool Overlay::is_recording_paused() const {
        return recording_status == RecordingStatus::RECORD && paused;
    }

    bool Overlay::should_exit(std::string &reason) const {
        reason.clear();
        if(do_exit && !exit_pages_saved) {
            // Settings pages persist their edits when popped. Do it here,
            // outside any widget event handler, so tray/RPC/Exit program
            // don't lose unsaved changes and don't destroy a page mid-click.
            exit_pages_saved = true;
            const_cast<Overlay *>(this)->while_pop_pages_before_exit();
        }
        if(do_exit)
            reason = exit_reason;
        return do_exit;
    }

    void Overlay::while_pop_pages_before_exit() {
        while(!page_stack.empty())
            page_stack.pop();
    }

    void Overlay::exit(std::string_view reason) {
        do_exit = true;
        exit_reason = reason;
    }

    void Overlay::go_back_to_old_ui() {
        const bool inside_flatpak = getenv("FLATPAK_ID") != NULL;
        exit(inside_flatpak ? "back-to-old-ui" : "exit");
    }

    void Overlay::cancel_region_selection() {
        if(region_selector)
            region_selector->cancel();
    }

    const Config& Overlay::get_config() const {
        return config;
    }

    void Overlay::reload_config() {
        const SupportedCaptureOptions capture_options = get_supported_capture_options(gsr_info);
        std::optional<Config> new_config = read_config(capture_options);
        if(new_config)
            config = std::move(new_config.value());
    }

    void Overlay::unbind_all_keyboard_hotkeys() {
        if(global_hotkeys)
            global_hotkeys->unbind_all_keys();
    }

    void Overlay::rebind_all_keyboard_hotkeys() {
        unbind_all_keyboard_hotkeys();
        if(global_hotkeys)
            bind_hotkeys(global_hotkeys.get(), this, on_region_selected != nullptr);
    }

    void Overlay::unbind_all_joystick_hotkeys() {
        if(global_hotkeys_js)
            global_hotkeys_js->unbind_all_keys();
    }

    void Overlay::recreate_joystick_hotkeys(std::string_view hotkey_enable_option) {
        global_hotkeys_js.reset();
        if(hotkey_enable_option == "enable_hotkeys")
            global_hotkeys_js = register_joystick_hotkeys(this);
        else if(hotkey_enable_option == "disable_hotkeys")
            global_hotkeys_js.reset();
    }

    void Overlay::rebind_all_joystick_hotkeys() {
        if(global_hotkeys_js)
            global_hotkeys_js->set_bindings(get_joystick_hotkey_bindings(config.main_config));
    }

    void Overlay::set_notification_speed(NotificationSpeed notification_speed) {
        switch(notification_speed) {
            case NotificationSpeed::SLOW:
                notification_duration_multiplier = 2.0;
                break;
            case NotificationSpeed::NORMAL:
                notification_duration_multiplier = 1.0;
                break;
            case NotificationSpeed::FAST:
                notification_duration_multiplier = 0.3;
                break;
        }
    }

    static void string_replace_characters(char *str, const char *characters_to_replace, char new_character) {
        for(; *str != '\0'; ++str) {
            for(const char *p = characters_to_replace; *p != '\0'; ++p) {
                if(*str == *p)
                    *str = new_character;
            }
        }
    }

    static std::string to_duration_string(double duration_sec) {
        int seconds = ceil(duration_sec);

        const int hours = seconds / 60 / 60;
        seconds -= (hours * 60 * 60);

        const int minutes = seconds / 60;
        seconds -= (minutes * 60);

        std::string result;
        if(hours > 0) {
            if (Translation::instance().plural_numbers_are_complex()) {
                result += TRPF("%d hour", hours, hours);
            }
            else {
                if(hours == 1)
                    result += TRF("%d hour", hours);
                else
                    result += TRF("%d hours", hours);
            }
        }

        if(minutes > 0) {
            if(!result.empty())
                result += " ";

            if (Translation::instance().plural_numbers_are_complex()) {
                result += TRPF("%d minute", minutes, minutes);
            }
            else {
                if(minutes == 1)
                    result += TRF("%d minute", minutes);
                else
                    result += TRF("%d minutes", minutes);
            }
        }

        if(seconds > 0 || (hours == 0 && minutes == 0)) {
            if(!result.empty())
                result += " ";

            if (Translation::instance().plural_numbers_are_complex()) {
                result += TRPF("%d second", seconds, seconds);
            }
            else {
                if(seconds == 1)
                    result += TRF("%d second", seconds);
                else
                    result += TRF("%d seconds", seconds);
            }
        }

        return result;
    }

    double Overlay::get_replay_buffer_duration_seconds() {
        return std::min(replay_duration_clock.get_elapsed_time_seconds(), (double)current_recording_config.replay_config.replay_time);
    }

    double Overlay::get_recording_duration_seconds() {
        return recording_duration_clock.get_elapsed_time_seconds() - paused_total_time_seconds - (paused ? paused_clock.get_elapsed_time_seconds() : 0.0);
    }

    uint32_t Overlay::get_active_ui_timers() const {
        uint32_t active_timers = 0;
        if(recording_status == RecordingStatus::REPLAY)
            active_timers |= ui_timer_replay;
        if(recording_status == RecordingStatus::RECORD || replay_recording)
            active_timers |= ui_timer_recording;
        if(recording_status == RecordingStatus::STREAM)
            active_timers |= ui_timer_streaming;
        return active_timers;
    }

    void Overlay::update_ui_timers() {
        ui_timers_update_clock.restart();
        shown_ui_timers = get_active_ui_timers();
        if(!replay_dropdown_button_ptr || !record_dropdown_button_ptr || !stream_dropdown_button_ptr)
            return;

        replay_dropdown_button_ptr->set_text_above(shown_ui_timers & ui_timer_replay ? format_duration(get_replay_buffer_duration_seconds()) : "");
        record_dropdown_button_ptr->set_text_above(shown_ui_timers & ui_timer_recording ? format_duration(get_recording_duration_seconds()) : "");
        stream_dropdown_button_ptr->set_text_above(shown_ui_timers & ui_timer_streaming ? format_duration(streaming_duration_clock.get_elapsed_time_seconds()) : "");
    }

    double Overlay::get_time_passed_in_replay_buffer_seconds() {
        double replay_duration_sec = replay_saved_duration_sec;
        if(replay_duration_sec > current_recording_config.replay_config.replay_time)
            replay_duration_sec = current_recording_config.replay_config.replay_time;
        if(replay_save_duration_min > 0 && replay_duration_sec > replay_save_duration_min * 60)
            replay_duration_sec = replay_save_duration_min * 60;
        return replay_duration_sec;
    }

    static Clipboard::FileType filename_to_clipboard_file_type(const std::string &filename) {
        if(ends_with(filename, ".jpg") || ends_with(filename, ".jpeg"))
            return Clipboard::FileType::JPG;
        else if(ends_with(filename, ".png"))
            return Clipboard::FileType::PNG;
        assert(false);
        return Clipboard::FileType::PNG;
    }

    // Returns true if the process (or one of its parent processes) is a game.
    // This is checked by gsr-game-tracker on the host, since the process ids are host process ids
    static bool is_game_process_tree_pid(pid_t pid) {
        const std::string pid_str = std::to_string(pid);
        std::string output;
        const bool is_flatpak = getenv("FLATPAK_ID") != nullptr;
        if(is_flatpak) {
            const char *args[] = { "flatpak-spawn", "--host", "--", flatpak_gsr_game_tracker_path, "--check-pid", pid_str.c_str(), NULL };
            return exec_program_get_stdout(args, output, false) == 0;
        } else {
            const char *args[] = { "sgsr-game-tracker", "--check-pid", pid_str.c_str(), NULL };
            return exec_program_get_stdout(args, output, false) == 0;
        }
    }

    // Returns an empty string if the focused window doesn't belong to a game
    std::string Overlay::get_focused_game_name(const FocusedWindow &focused_window) {
        if(!game_running || focused_window.pid <= 0 || !is_game_process_tree_pid(focused_window.pid))
            return "";

        // Games that aren't steam games don't have a name, so the focused window title is used instead
        if(tracked_game_name.empty())
            tracked_game_name = focused_window.title;
        return tracked_game_name;
    }

    static std::string sanitize_application_name(const std::string &app_name) {
        std::string name = strip(window_title_utf8_sanitize(app_name.c_str(), app_name.size()));
        truncate_string_bytes(name, max_game_name_size_bytes);
        return strip(name);
    }

    static std::string application_name_to_filename(const std::string &app_name) {
        std::string filename = sanitize_application_name(app_name);
        // Windows doesn't like these characters, and linux doesn't like "/", which is included there as well
        string_replace_characters(filename.data(), "<>:\"/\\|?*", ' ');
        filename = strip(filename);
        // "." and ".." would refer to the save directory itself when saving in the game folder
        if(filename == "." || filename == "..")
            filename.clear();
        return filename;
    }

    static std::string get_captured_application_folder_name(const std::string &option, const std::string &focused_game_name, const std::string &focused_window_title) {
        if(option == "yes_only_games") {
            std::string name = application_name_to_filename(focused_game_name);
            if(name.empty())
                name = "Desktop";
            return name;
        }

        if(option != "yes")
            return "";

        std::string name = application_name_to_filename(focused_game_name.empty() ? focused_window_title : focused_game_name);
        if(name.empty())
            name = "Desktop";
        return name;
    }

    static std::string get_captured_application_name(const std::string &option, const std::string &focused_game_name, const std::string &focused_window_title) {
        if(option == "yes_only_games")
            return application_name_to_filename(focused_game_name);

        if(option != "yes")
            return "";

        std::string name = application_name_to_filename(focused_game_name.empty() ? focused_window_title : focused_game_name);
        if(name.empty())
            name = "Desktop";
        return name;
    }

    void Overlay::rename_file_to_game_name(std::string &filepath, const std::string &game_name) {
        if(game_name.empty())
            return;

        const std::string filename = filepath_get_filename(filepath.c_str());
        std::string new_filepath = filepath_get_directory(filepath.c_str()) + "/" + game_name + " - " + get_date_str(true) + filepath_get_file_extension(filename);
        if(file_rename(filepath.c_str(), new_filepath.c_str()))
            filepath = std::move(new_filepath);
    }

    void Overlay::save_video_in_current_game_directory(std::string &video_filepath, const std::string &game_name, NotificationType notification_type) {
        const std::string video_filename = filepath_get_filename(video_filepath.c_str());
        std::string focused_window_name = game_name;

        std::string video_directory = filepath_get_directory(video_filepath.c_str()) + "/" + focused_window_name;
        create_directory_recursive(video_directory.data());

        const std::string new_video_filepath = video_directory + "/" + video_filename;
        file_rename(video_filepath.c_str(), new_video_filepath.c_str());
        video_filepath = new_video_filepath;

        truncate_string(focused_window_name, 40);
        const char *capture_target = nullptr;
        char msg[512];

        switch(notification_type) {
            case NotificationType::RECORD: {
                if(!config.record_config.record_options.show_notifications)
                    return;

                const std::string duration_str = to_duration_string(get_recording_duration_seconds());
                snprintf(msg, sizeof(msg), TR("Saved a %s recording of %s to \"%s\""),
                    duration_str.c_str(),
                    recording_capture_display_name.c_str(), focused_window_name.c_str());
                capture_target = recording_capture_target.c_str();
                break;
            }
            case NotificationType::REPLAY: {
                if(!config.replay_config.record_options.show_notifications)
                    return;

                const std::string duration_str = to_duration_string(get_time_passed_in_replay_buffer_seconds());
                snprintf(msg, sizeof(msg), TR("Saved a %s replay of %s to \"%s\""),
                    duration_str.c_str(),
                    recording_capture_display_name.c_str(), focused_window_name.c_str());
                capture_target = recording_capture_target.c_str();
                break;
            }
            case NotificationType::SCREENSHOT: {
                if(!config.screenshot_config.show_notifications)
                    return;

                snprintf(msg, sizeof(msg), TR("Saved a screenshot of %s to \"%s\""),
                    capture_target_get_notification_name(screenshot_capture_target.c_str(), true).c_str(), focused_window_name.c_str());
                capture_target = screenshot_capture_target.c_str();
                break;
            }
            case NotificationType::NONE:
            case NotificationType::STREAM:
            case NotificationType::NOTICE:
            case NotificationType::VIDEO_EDITOR:
                break;
        }
        show_notification(msg, notification_timeout_seconds, mgl::Color(255, 255, 255), get_color_theme().tint_color, notification_type, capture_target);
    }

    static bool organizes_captured_files(const std::string &organize_into_folders, const std::string &name_after_captured_application) {
        return organize_into_folders != "no" || name_after_captured_application != "no";
    }

    CapturedApplication Overlay::get_captured_application() {
        const FocusedWindow focused_window = desktop_environment->get_focused_window();
        return { focused_window.title, get_focused_game_name(focused_window) };
    }

    // Returns true if the file was moved into a game folder, in which case a notification has already been shown
    bool Overlay::organize_captured_file(std::string &filepath, const CapturedApplication &captured_application, const std::string &organize_into_folders, const std::string &name_after_captured_application, NotificationType notification_type) {
        const std::string folder_name = get_captured_application_folder_name(organize_into_folders, captured_application.game_name, captured_application.window_title);
        const std::string file_game_name = get_captured_application_name(name_after_captured_application, captured_application.game_name, captured_application.window_title);

        rename_file_to_game_name(filepath, file_game_name);

        if(folder_name.empty())
            return false;

        save_video_in_current_game_directory(filepath, folder_name, notification_type);
        return true;
    }

    bool Overlay::save_recorded_video(std::string &filepath, RecordedVideoType type, const std::string &organize_into_folders, const std::string &name_after_captured_application, NotificationType notification_type) {
        const CapturedApplication captured_application = get_captured_application();
        const bool saved_in_game_folder = organize_captured_file(filepath, captured_application, organize_into_folders, name_after_captured_application, notification_type);
        add_recorded_video(type, filepath, sanitize_application_name(captured_application.game_name), get_tool_path("gsr-video-metadata"));
        return saved_in_game_folder;
    }

    static void run_custom_script(const std::string &custom_script, std::initializer_list<const char*> script_args) {
        if(strip(custom_script).empty())
            return;

#ifdef _WIN32
        std::vector<const char*> args = { "cmd.exe", "/c", custom_script.c_str() };
        args.insert(args.end(), script_args);
        args.push_back(nullptr);
        exec_program_on_host_daemonized(args.data());
#else
        const std::string command = custom_script + " \"$@\"";
        std::vector<const char*> args = { "/bin/sh", "-c", command.c_str(), "/bin/sh" };
        args.insert(args.end(), script_args);
        args.push_back(nullptr);
        exec_program_on_host_daemonized(args.data());
#endif
    }

    void Overlay::on_replay_saved(const char *replay_saved_filepath) {
        replay_save_show_notification = false;

        std::string filepath = replay_saved_filepath;
        const bool saved_in_game_folder = save_recorded_video(filepath, RecordedVideoType::REPLAY, config.replay_config.organize_into_folders, config.replay_config.name_after_captured_application, NotificationType::REPLAY);
        if(!saved_in_game_folder && config.replay_config.record_options.show_notifications) {
            const std::string duration_str = to_duration_string(get_time_passed_in_replay_buffer_seconds());

            char msg[512];
            snprintf(msg, sizeof(msg), TR("Saved a %s replay of %s"),
                duration_str.c_str(),
                recording_capture_display_name.c_str());
            show_notification(msg, notification_timeout_seconds, mgl::Color(255, 255, 255), get_color_theme().tint_color, NotificationType::REPLAY, recording_capture_target.c_str());
        }

        if(led_indicator && config.replay_config.record_options.use_led_indicator)
            led_indicator->blink();

        run_custom_script(config.replay_config.custom_script, { filepath.c_str(), "replay" });
    }

    void Overlay::process_gsr_game_tracker_output() {
        char buffer[1024];
        if(gsr_game_tracker_process_output_file) {
            char *line = fgets(buffer, sizeof(buffer), gsr_game_tracker_process_output_file);
            if(!line || line[0] == '\0') {
                if(!line)
                    clearerr(gsr_game_tracker_process_output_file);
                return;
            }

            if(strncmp(line, "Game launched", 13) == 0) {
                game_tracker_status_updated_start_time = gsr::get_frame_start_time_seconds();
                game_replay_action = GameReplayAction::START;
                game_running = true;
                tracked_game_name.clear();

                // Format: "Game launched <pid> <name>", where the name is optional and may contain spaces
                // %n is only set if the pid was read
                int name_offset = 0;
                sscanf(line + 13, " %*d %n", &name_offset);
                if(name_offset > 0) {
                    tracked_game_name = line + 13 + name_offset;
                    while(!tracked_game_name.empty() && (tracked_game_name.back() == '\n' || tracked_game_name.back() == '\r'))
                        tracked_game_name.pop_back();
                }
            } else if(strncmp(line, "Game exited", 11) == 0) {
                game_tracker_status_updated_start_time = gsr::get_frame_start_time_seconds();
                game_replay_action = GameReplayAction::STOP;
                game_running = false;
                tracked_game_name.clear();
            }

        } else if(gsr_game_tracker_process_output_fd > 0) {
            read(gsr_game_tracker_process_output_fd, buffer, sizeof(buffer));
        }
    }

    void Overlay::process_gsr_output() {
        if(replay_save_show_notification && gsr::get_frame_start_time_seconds() - replay_save_time >= saving_notification_timeout_seconds) {
            replay_save_show_notification = false;
            if(config.replay_config.record_options.show_notifications)
                show_notification(TR("Saving replay, this might take some time"), notification_timeout_seconds, mgl::Color(255, 255, 255), get_color_theme().tint_color, NotificationType::REPLAY);
        }

        char buffer[1024];
        if(gpu_screen_recorder_process_output_file) {
            char *line = fgets(buffer, sizeof(buffer), gpu_screen_recorder_process_output_file);
            if(line)
                process_gsr_output_line(line);
            else
                clearerr(gpu_screen_recorder_process_output_file);
        } else if(gpu_screen_recorder_process_output_fd > 0) {
            read(gpu_screen_recorder_process_output_fd, buffer, sizeof(buffer));
        }
    }

    void Overlay::process_remaining_replay_recording_output() {
        if(!gpu_screen_recorder_process_output_file)
            return;

        char buffer[1024];
        while(replay_recording && fgets(buffer, sizeof(buffer), gpu_screen_recorder_process_output_file))
            process_gsr_output_line(buffer);
    }

    void Overlay::process_gsr_output_line(char *line) {
        int line_len = strlen(line);
        if(line_len == 0)
            return;

        if(line[line_len - 1] == '\n') {
            line[line_len - 1] = '\0';
            line_len -= 1;
        }

        const std::string_view line_view{line, (size_t)line_len};
        if(starts_with(line_view, "gsr error: ")) {
            //show_notification(line + 11, notification_error_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), recording_status_to_notification_type(recording_status), nullptr, NotificationLevel::ERROR);
            if(replay_recording && ends_with(line_view, "recording")) {
                std::string dummy;
                on_stop_recording(1, dummy);
            } else if(recording_status == RecordingStatus::REPLAY && ends_with(line_view, "replay")) {
                show_notification(TR("Failed to save replay, make sure the replay save directory is mounted and writable"), notification_error_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), NotificationType::REPLAY, nullptr, NotificationLevel::ERROR);
                replay_save_show_notification = false;
            }
            return;
        }

        const std::string video_filepath = filepath_get_filename(line);
        if(starts_with(video_filepath, "Video_")) {
            record_filepath = line;
            on_stop_recording(0, record_filepath);
            return;
        }

        switch(recording_status) {
            case RecordingStatus::NONE:
                break;
            case RecordingStatus::REPLAY:
                on_replay_saved(line);
                break;
            case RecordingStatus::RECORD:
                break;
            case RecordingStatus::STREAM:
                break;
        }
    }

    void Overlay::on_gsr_process_error(int exit_code, NotificationType notification_type) {
        fprintf(stderr, "Warning: sgsr (%d) exited with exit status %d\n", (int)gpu_screen_recorder_process, exit_code);
        if(exit_code == 50) {
            show_notification(TR("Desktop portal capture failed. Either you canceled the desktop portal or your Wayland compositor doesn't support desktop portal capture or it's incorrectly setup on your system."), notification_error_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), notification_type, nullptr, NotificationLevel::ERROR);
        } else if(exit_code == 51) {
            show_notification(TR("Monitor capture failed. The monitor you are trying to capture is invalid. Please validate your capture settings."), notification_error_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), notification_type, nullptr, NotificationLevel::ERROR);
        } else if(exit_code == 52) {
            show_notification(TR("Capture failed. Neither H264, HEVC nor AV1 video codecs are supported on your system or you are trying to capture at a resolution higher than your system supports for each video codec."), 10.0, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), notification_type, nullptr, NotificationLevel::ERROR);
        } else if(exit_code == 53) {
            show_notification(TR("Capture failed. Your system doesn't support the resolution you are trying to record at with the video codec you have chosen. Change capture resolution or video codec and try again. Note: AV1 supports the highest resolution, then HEVC and then H264."), 10.0, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), notification_type, nullptr, NotificationLevel::ERROR);
        } else if(exit_code == 54) {
            show_notification(TR("Capture failed. Your system doesn't support the video codec you have chosen. Change video codec and try again."), notification_error_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), notification_type, nullptr, NotificationLevel::ERROR);
        } else if(exit_code == 60) {
            show_notification(TR("Stopped capture because the user canceled the desktop portal"), notification_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), notification_type, nullptr, NotificationLevel::ERROR);
        } else {
            const char *prefix = "";
            switch(notification_type) {
                case NotificationType::NONE:
                case NotificationType::NOTICE:
                case NotificationType::VIDEO_EDITOR:
                    break;
                case NotificationType::SCREENSHOT:
                    prefix = TR("Failed to take a screenshot");
                    break;
                case NotificationType::RECORD:
                    prefix = TR("Failed to start/save recording");
                    break;
                case NotificationType::REPLAY:
                    prefix = TR("Replay stopped because of an error");
                    break;
                case NotificationType::STREAM:
                    prefix = TR("Streaming stopped because of an error");
                    break;
            }

            char msg[256];
            snprintf(msg, sizeof(msg), TR("%s. Verify if settings are correct"), prefix);
            show_notification(msg, notification_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), notification_type, nullptr, NotificationLevel::ERROR);
        }
    }

    void Overlay::update_gsr_process_status() {
        if(gpu_screen_recorder_process <= 0)
            return;

#ifdef _WIN32
        if(process_is_running(gpu_screen_recorder_process))
            return;
        const int exit_code = process_get_exit_code(gpu_screen_recorder_process);
#else
        int status;
        if(waitpid(gpu_screen_recorder_process, &status, WNOHANG) == 0) {
            // Still running
            return;
        }

        int exit_code = -1;
        if(WIFEXITED(status))
            exit_code = WEXITSTATUS(status);
#endif

        process_remaining_replay_recording_output();
        close_gpu_screen_recorder_output();

        switch(recording_status) {
            case RecordingStatus::NONE:
                break;
            case RecordingStatus::REPLAY: {
                replay_save_duration_min = 0;
                update_ui_replay_stopped();
                if(exit_code == 0) {
                    if(config.replay_config.record_options.show_notifications)
                        show_notification(TR("Replay stopped"), short_notification_timeout_seconds, mgl::Color(255, 255, 255), get_color_theme().tint_color, NotificationType::REPLAY);
                } else {
                    on_gsr_process_error(exit_code, NotificationType::REPLAY);
                }

                if(led_indicator)
                    led_indicator->set_led(false);

                break;
            }
            case RecordingStatus::RECORD: {
                update_ui_recording_stopped();
                on_stop_recording(exit_code, record_filepath);

                if(led_indicator)
                    led_indicator->set_led(false);
                break;
            }
            case RecordingStatus::STREAM: {
                update_ui_streaming_stopped();
                if(exit_code == 0) {
                    if(config.streaming_config.record_options.show_notifications)
                        show_notification(TR("Streaming has stopped"), short_notification_timeout_seconds, mgl::Color(255, 255, 255), get_color_theme().tint_color, NotificationType::STREAM);
                } else {
                    on_gsr_process_error(exit_code, NotificationType::STREAM);
                }

                if(led_indicator)
                    led_indicator->set_led(false);
                break;
            }
        }

        gpu_screen_recorder_process = -1;
        gsr_ipc_socket_path.clear();
        recording_status = RecordingStatus::NONE;
        replay_launched_manually = true;
    }

    void Overlay::update_gsr_screenshot_process_status() {
        if(gpu_screen_recorder_screenshot_process <= 0)
            return;

#ifdef _WIN32
        if(process_is_running(gpu_screen_recorder_screenshot_process))
            return;
        const int exit_code = process_get_exit_code(gpu_screen_recorder_screenshot_process);
#else
        int status;
        if(waitpid(gpu_screen_recorder_screenshot_process, &status, WNOHANG) == 0) {
            // Still running
            return;
        }

        int exit_code = -1;
        if(WIFEXITED(status))
            exit_code = WEXITSTATUS(status);
#endif

        if(exit_code == 0) {
            const ScreenshotConfig &screenshot_config = config.screenshot_config;
            const bool saved_in_game_folder = screenshot_config.save_screenshot_to_disk
                && organizes_captured_files(screenshot_config.organize_into_folders, screenshot_config.name_after_captured_application)
                && organize_captured_file(screenshot_filepath, get_captured_application(), screenshot_config.organize_into_folders, screenshot_config.name_after_captured_application, NotificationType::SCREENSHOT);
            if(!saved_in_game_folder && config.screenshot_config.show_notifications) {
                char msg[512];
                snprintf(msg, sizeof(msg), TR("Saved a screenshot of %s"), capture_target_get_notification_name(screenshot_capture_target.c_str(), true).c_str());
                show_notification(msg, notification_timeout_seconds, mgl::Color(255, 255, 255), get_color_theme().tint_color, NotificationType::SCREENSHOT, screenshot_capture_target.c_str());
            }

            if(config.screenshot_config.save_screenshot_to_clipboard && clipboard)
                clipboard->set_current_file(screenshot_filepath, filename_to_clipboard_file_type(screenshot_filepath));

            if(led_indicator && config.screenshot_config.use_led_indicator)
                led_indicator->blink();

            run_custom_script(config.screenshot_config.custom_script, { screenshot_filepath.c_str() });
        } else {
            fprintf(stderr, "Warning: sgsr (%d) exited with exit status %d\n", (int)gpu_screen_recorder_screenshot_process, exit_code);
            show_notification(TR("Failed to take a screenshot. Verify if settings are correct"), notification_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), NotificationType::SCREENSHOT, nullptr, NotificationLevel::ERROR);
        }

        gpu_screen_recorder_screenshot_process = -1;
    }

    void Overlay::replay_status_update_status() {
        const double frame_start_time_seconds = gsr::get_frame_start_time_seconds();
        if(frame_start_time_seconds - replay_status_update_time < replay_status_update_check_timeout_seconds)
            return;

        replay_status_update_time = frame_start_time_seconds;
        update_power_supply_status();
        update_replay_program_startup_status();
    }

    // TODO: Instead of checking power supply status periodically listen to power supply event
    void Overlay::update_power_supply_status() {
        if(replay_startup_mode == ReplayStartupMode::DONT_TURN_ON_AUTOMATICALLY)
            return;

        power_supply_connected = power_supply_online_filepath.empty() || power_supply_is_connected(power_supply_online_filepath.c_str());
    }

    bool Overlay::replay_program_autostart_capture_options_available() {
        return are_all_audio_tracks_available_to_capture(config.replay_config.record_options.audio_tracks_list) && is_webcam_available_to_capture(config.replay_config.record_options);
    }

    void Overlay::update_replay_program_startup_status() {
        if(replay_startup_mode != ReplayStartupMode::TURN_ON_AT_SYSTEM_STARTUP)
            return;

        if(config.replay_config.only_start_replay_if_power_supply_connected) {
            if(recording_status == RecordingStatus::NONE) {
                if(replay_program_autostart_capture_options_available() || replay_launched_once) {
                    const bool power_supply_connected_status_changed = power_supply_connected != replay_program_startup_power_supply_connected;
                    replay_program_startup_power_supply_connected = power_supply_connected;

                    if(power_supply_connected_status_changed && power_supply_connected)
                        on_press_start_replay(false, false);
                }
            } else if(recording_status == RecordingStatus::REPLAY) {
                const bool power_supply_connected_status_changed = power_supply_connected != replay_program_startup_power_supply_connected;
                replay_program_startup_power_supply_connected = power_supply_connected;

                if(power_supply_connected_status_changed && !power_supply_connected && !replay_launched_manually)
                    on_press_start_replay(false, false);
            }
        } else {
            if(recording_status == RecordingStatus::NONE && !replay_launched_once) {
                if(replay_program_autostart_capture_options_available())
                    on_press_start_replay(false, false);
            }
        }
    }

    void Overlay::update_gsr_game_tracker_replay_status() {
        if(replay_startup_mode != ReplayStartupMode::TURN_ON_AT_GAME_LAUNCH)
            return;

        if(gsr::get_frame_start_time_seconds() - game_tracker_status_updated_start_time < game_tracker_status_check_timeout_seconds)
            return;

        const bool power_supply_allows_start = !config.replay_config.only_start_replay_if_power_supply_connected || power_supply_connected;
        const bool power_supply_disconnected = config.replay_config.only_start_replay_if_power_supply_connected && !power_supply_connected;

        if(replay_launched_manually)
            game_replay_action = GameReplayAction::IDLE;

        if(recording_status == RecordingStatus::NONE && game_replay_action == GameReplayAction::START && power_supply_allows_start) {
            on_press_start_replay(false, false);
        } else if(recording_status == RecordingStatus::REPLAY && (game_replay_action == GameReplayAction::STOP || power_supply_disconnected)) {
            on_press_start_replay(false, false);
        }

        game_replay_action = GameReplayAction::IDLE;
    }

    void Overlay::on_stop_recording(int exit_code, std::string &video_filepath) {
        if(recording_status == RecordingStatus::NONE)
            return;

        if(exit_code == 0) {
            const RecordedVideoType video_type = recording_status == RecordingStatus::STREAM ? RecordedVideoType::STREAM : RecordedVideoType::REGULAR;
            const bool saved_in_game_folder = save_recorded_video(video_filepath, video_type, config.record_config.organize_into_folders, config.record_config.name_after_captured_application, NotificationType::RECORD);
            if(!saved_in_game_folder && config.record_config.record_options.show_notifications) {
                const std::string duration_str = to_duration_string(get_recording_duration_seconds());

                char msg[512];
                snprintf(msg, sizeof(msg), TR("Saved a %s recording of %s"),
                    duration_str.c_str(),
                    capture_target_get_notification_name(recording_capture_target.c_str(), true).c_str());
                show_notification(msg, notification_timeout_seconds, mgl::Color(255, 255, 255), get_color_theme().tint_color, NotificationType::RECORD, recording_capture_target.c_str());
            }

            if(led_indicator) {
                if(recording_status == RecordingStatus::REPLAY && !current_recording_config.replay_config.record_options.use_led_indicator)
                    led_indicator->set_led(false);
                else if(recording_status == RecordingStatus::STREAM && !current_recording_config.streaming_config.record_options.use_led_indicator)
                    led_indicator->set_led(false);
                else if(config.record_config.record_options.use_led_indicator)
                    led_indicator->blink();
            }

            run_custom_script(config.record_config.custom_script, { video_filepath.c_str(), "regular" });
        } else {
            on_gsr_process_error(exit_code, NotificationType::RECORD);
        }

        update_ui_recording_stopped();
        replay_recording = false;
    }

    void Overlay::update_ui_recording_paused() {
        if(!visible || recording_status != RecordingStatus::RECORD)
            return;

        record_dropdown_button_ptr->set_description(TR("Paused"));
        record_dropdown_button_ptr->set_item_label("pause", TR("Unpause"));
        record_dropdown_button_ptr->set_item_icon("pause", &get_theme().play_texture);
    }

    void Overlay::update_ui_recording_unpaused() {
        if(!visible || recording_status != RecordingStatus::RECORD)
            return;

        record_dropdown_button_ptr->set_description(TR("Recording"));
        record_dropdown_button_ptr->set_item_label("pause", TR("Pause"));
        record_dropdown_button_ptr->set_item_icon("pause", &get_theme().pause_texture);
    }

    void Overlay::update_ui_recording_started() {
        if(!visible)
            return;

        record_dropdown_button_ptr->set_item_label("start", TR("Stop and save"));
        record_dropdown_button_ptr->set_activated(true);
        record_dropdown_button_ptr->set_description(TR("Recording"));
        record_dropdown_button_ptr->set_item_icon("start", &get_theme().stop_texture);
        record_dropdown_button_ptr->set_item_enabled("pause", recording_status == RecordingStatus::RECORD);
    }

    void Overlay::update_ui_recording_stopped() {
        if(!visible)
            return;

        record_dropdown_button_ptr->set_item_label("start", TR("Start"));
        record_dropdown_button_ptr->set_activated(false);
        record_dropdown_button_ptr->set_description(TR("Not recording"));
        record_dropdown_button_ptr->set_item_icon("start", &get_theme().play_texture);

        record_dropdown_button_ptr->set_item_label("pause", TR("Pause"));
        record_dropdown_button_ptr->set_item_icon("pause", &get_theme().pause_texture);
        record_dropdown_button_ptr->set_item_enabled("pause", false);
        update_upause_status();
        replay_recording = false;
    }

    void Overlay::update_ui_streaming_started() {
        if(!visible)
            return;

        stream_dropdown_button_ptr->set_item_label("start", TR("Stop"));
        stream_dropdown_button_ptr->set_activated(true);
        stream_dropdown_button_ptr->set_description(TR("Streaming"));
        stream_dropdown_button_ptr->set_item_icon("start", &get_theme().stop_texture);
    }

    void Overlay::update_ui_streaming_stopped() {
        if(!visible)
            return;

        stream_dropdown_button_ptr->set_item_label("start", TR("Start"));
        stream_dropdown_button_ptr->set_activated(false);
        stream_dropdown_button_ptr->set_description(TR("Not streaming"));
        stream_dropdown_button_ptr->set_item_icon("start", &get_theme().play_texture);
        update_ui_recording_stopped();
    }

    void Overlay::update_ui_replay_started() {
        if(!visible)
            return;

        replay_dropdown_button_ptr->set_item_label("start", TR("Turn off"));
        replay_dropdown_button_ptr->set_activated(true);
        replay_dropdown_button_ptr->set_description(TR("On"));
        replay_dropdown_button_ptr->set_item_icon("start", &get_theme().stop_texture);
        replay_dropdown_button_ptr->set_item_enabled("save", true);
    }

    void Overlay::update_ui_replay_stopped() {
        if(!visible)
            return;

        replay_dropdown_button_ptr->set_item_label("start", TR("Turn on"));
        replay_dropdown_button_ptr->set_activated(false);
        replay_dropdown_button_ptr->set_description(TR("Off"));
        replay_dropdown_button_ptr->set_item_icon("start", &get_theme().play_texture);
        replay_dropdown_button_ptr->set_item_enabled("save", false);
        update_ui_recording_stopped();
    }

    static std::string container_to_file_extension(const std::string &container) {
        if(container == "matroska")
            return "mkv";
        else if(container == "mpegts")
            return "ts";
        else if(container == "hls")
            return "m3u8";
        else
            return container;
    }

    static std::vector<std::string> create_audio_tracks_cli_args(const std::vector<AudioTrack> &audio_tracks, const GsrInfo &gsr_info) {
        std::vector<std::string> result;
        result.reserve(audio_tracks.size());

        for(const AudioTrack &audio_track : audio_tracks) {
            bool has_audio = false;
            std::string audio_track_merged;
            int num_app_audio = 0;

            if(!audio_track.name.empty())
                audio_track_merged = "name:" + audio_track.name;

            for(const std::string &audio_input_name : audio_track.audio_inputs) {
                std::string new_audio_input_name = audio_input_name;
                const bool is_app_audio = starts_with(new_audio_input_name, "app:");
                if(is_app_audio && !gsr_info.system_info.supports_app_audio) {
                    // No silent drop: warn loudly. The CLI will fail fast on
                    // app: without PipeWire instead of recording wrong audio.
                    fprintf(stderr, "Warning: application audio '%s' requires PipeWire (supports_app_audio=no), keeping it so recording fails fast instead of silently dropping it\n", new_audio_input_name.c_str());
                }

                if(is_app_audio && audio_track.application_audio_invert)
                    new_audio_input_name.replace(0, 4, "app-inverse:");

                if(is_app_audio)
                    ++num_app_audio;

                if(!audio_track_merged.empty())
                    audio_track_merged += "|";

                audio_track_merged += new_audio_input_name;
                has_audio = true;
            }

            if(num_app_audio == 0 && audio_track.application_audio_invert) {
                if(!audio_track_merged.empty())
                    audio_track_merged += "|";

                audio_track_merged += "app-inverse:";
                has_audio = true;
            }

            if(has_audio)
                result.push_back(std::move(audio_track_merged));
        }

        return result;
    }

    void Overlay::add_region_command(std::vector<const char*> &args, char *region_str, int region_str_size) {
        Region region = region_selector ? region_selector->get_region_selection(wayland_dpy) : Region{};
        if(region.size.x <= 32 && region.size.y <= 32) {
            region.size.x = 0;
            region.size.y = 0;
        }
        snprintf(region_str, region_str_size, "%dx%d+%d+%d", region.size.x, region.size.y, region.pos.x, region.pos.y);
        args.push_back("-region");
        args.push_back(region_str);
    }

#ifdef _WIN32
    const std::string& Overlay::ensure_gsr_ipc_socket_path() {
        // Give the overlay a live control channel to sgsr.exe so pause,
        // replay-save and the OBS-style volume sliders work while recording.
        static std::atomic<unsigned int> ipc_sequence{0};
        if(gsr_ipc_socket_path.empty()) {
            char temp_dir[MAX_PATH * 4]{};
            const DWORD length = GetTempPathA((DWORD)sizeof(temp_dir), temp_dir);
            std::string directory = length > 0 ? std::string(temp_dir, length) : std::string(".");
            while(!directory.empty() && (directory.back() == '\\' || directory.back() == '/'))
                directory.pop_back();
            gsr_ipc_socket_path = directory + "\\sgsr-" + std::to_string(GetCurrentProcessId()) + "-" +
                std::to_string(ipc_sequence.fetch_add(1)) + ".sock";
            DeleteFileA(gsr_ipc_socket_path.c_str());
        }
        return gsr_ipc_socket_path;
    }
#endif

    void Overlay::add_common_gpu_screen_recorder_args(
        std::vector<const char*> &args,
        const MainConfig &main_config,
        const RecordOptions &record_options,
        const std::vector<std::string> &audio_tracks,
        const std::string &video_bitrate,
        const char *region,
        char *region_str,
        int region_str_size,
        const std::string &region_area_option,
        RecordForceType force_type)
    {
        CommonRecorderArgsInput input;
        input.main_config = main_config;
        input.record_options = record_options;
        input.audio_tracks = audio_tracks;
        input.video_bitrate = video_bitrate;
        input.resolution = region ? region : "";
        input.allow_portal_restore = force_type != RecordForceType::WINDOW;

        if(region_area_option == "region") {
            Region selected_region = region_selector ? region_selector->get_region_selection(wayland_dpy) : Region{};
            if(selected_region.size.x <= 32 && selected_region.size.y <= 32) {
                selected_region.size.x = 0;
                selected_region.size.y = 0;
            }
            snprintf(region_str, region_str_size, "%dx%d+%d+%d",
                selected_region.size.x, selected_region.size.y,
                selected_region.pos.x, selected_region.pos.y);
            input.region_command = region_str;
        }

#ifdef _WIN32
        input.ipc_path = ensure_gsr_ipc_socket_path();
#endif

        const std::vector<std::string> common_args = build_common_recorder_args(input);
        recorder_arg_strings = common_args;
        for(const std::string &arg : recorder_arg_strings)
            args.push_back(arg.c_str());
    }

    static bool validate_capture_target(const std::string &capture_target, const SupportedCaptureOptions &capture_options) {
#ifdef _WIN32
        // Explicit targets produced by the overlay capture source picker are
        // always valid as long as they carry a device name / HWND.
        if(starts_with(capture_target, "window:"))
            return capture_target.size() > 7;
        if(starts_with(capture_target, "monitor:"))
            return capture_target.size() > 8;
        if(capture_target == "screen")
            return capture_options.screen || !capture_options.monitors.empty();
#endif
        if(capture_target == "screen" && capture_options.screen)
            return true;
        if(capture_target == "window") {
            return capture_options.window;
        } else if(capture_target == "focused") {
            return capture_options.focused;
        } else if(capture_target == "region") {
            return capture_options.region;
        } else if(capture_target == "portal") {
            return capture_options.portal;
        } else if(capture_target == "focused_monitor") {
            return !capture_options.monitors.empty();
        } else {
            for(const GsrMonitor &monitor : capture_options.monitors) {
                if(capture_target == monitor.name)
                    return true;
            }
            return false;
        }
    }

    static std::string get_valid_capture_target(const std::string &capture_target, const SupportedCaptureOptions &capture_options) {
        std::string capture_target_clean = capture_target;
        if(starts_with(capture_target_clean, "HDMI-A"))
            capture_target_clean.replace(0, 6, "HDMI");

        for(const GsrMonitor &monitor : capture_options.monitors) {
            std::string monitor_name_clean = monitor.name;
            if(starts_with(monitor_name_clean, "HDMI-A"))
                monitor_name_clean.replace(0, 6, "HDMI");

            if(capture_target_clean == monitor_name_clean)
                return monitor.name;
        }

        return "";
    }

    std::string Overlay::get_capture_target(const std::string &capture_target, const SupportedCaptureOptions &capture_options) {
#ifdef _WIN32
        if(starts_with(capture_target, "window:") || starts_with(capture_target, "monitor:"))
            return capture_target;
        if(capture_target == "screen") {
            if(!capture_options.monitors.empty())
                return capture_options.monitors.front().name;
            return "focused";
        }
#endif
        if(capture_target == "window") {
#ifdef _WIN32
            // Use the window picked with the interactive click-to-pick
            // selector, or fall back to the foreground window.
            return !selected_window_target.empty() ? selected_window_target : "focused";
#else
            return "portal";
#endif
        } else if(capture_target == "focused_monitor") {
            std::string focused_monitor_name = get_focused_monitor_by_cursor(cursor_tracker.get());

            focused_monitor_name = get_valid_capture_target(focused_monitor_name, capture_options);
            if(!focused_monitor_name.empty())
                return focused_monitor_name;
            else if(!capture_options.monitors.empty())
                return capture_options.monitors.front().name;
            else
                return "";
        } else {
            return capture_target;
        }
    }

    void Overlay::prepare_gsr_output_for_reading() {
        if(gpu_screen_recorder_process_output_fd <= 0)
            return;

        set_program_pipe_nonblocking(gpu_screen_recorder_process_output_fd);
        gpu_screen_recorder_process_output_file = fdopen(gpu_screen_recorder_process_output_fd, "r");
        if(gpu_screen_recorder_process_output_file)
            gpu_screen_recorder_process_output_fd = -1;
    }

    void Overlay::on_press_save_replay() {
        if(recording_status != RecordingStatus::REPLAY || gpu_screen_recorder_process <= 0) {
            show_notification(TR("Instant Replay is turned off. Turn it on first with Alt+Shift+F10."), notification_error_timeout_seconds, mgl::Color(255, 100, 100), mgl::Color(255, 0, 0), NotificationType::REPLAY, nullptr, NotificationLevel::ERROR);
            return;
        }

        replay_save_duration_min = 0;
        replay_save_show_notification = true;
        replay_save_time = gsr::get_frame_start_time_seconds();
        replay_saved_duration_sec = replay_duration_clock.get_elapsed_time_seconds();
        if(replay_restart_on_save)
            replay_duration_clock.restart();

#ifdef _WIN32
        send_gsr_ipc_command("save-replay");
#else
        kill(gpu_screen_recorder_process, SIGUSR1);
#endif
    }

    void Overlay::on_press_save_replay_custom() {
        on_press_save_replay();
    }

    void Overlay::on_press_save_replay_1_min_replay() {
        if(recording_status != RecordingStatus::REPLAY || gpu_screen_recorder_process <= 0)
            return;

        if(current_recording_config.replay_config.replay_time < 60)
            return;

        replay_save_duration_min = 1;
        replay_save_show_notification = true;
        replay_save_time = gsr::get_frame_start_time_seconds();
        replay_saved_duration_sec = replay_duration_clock.get_elapsed_time_seconds();
#ifdef _WIN32
        send_gsr_ipc_command("save-replay 60");
#else
        kill(gpu_screen_recorder_process, SIGRTMIN+3);
#endif
    }

    void Overlay::on_press_save_replay_10_min_replay() {
        if(recording_status != RecordingStatus::REPLAY || gpu_screen_recorder_process <= 0)
            return;

        if(current_recording_config.replay_config.replay_time < 60 * 10)
            return;

        replay_save_duration_min = 10;
        replay_save_show_notification = true;
        replay_save_time = gsr::get_frame_start_time_seconds();
        replay_saved_duration_sec = replay_duration_clock.get_elapsed_time_seconds();
#ifdef _WIN32
        send_gsr_ipc_command("save-replay 600");
#else
        kill(gpu_screen_recorder_process, SIGRTMIN+5);
#endif
    }

    static const char* change_container_if_codec_not_supported(const char *video_codec, const char *container) {
        // sgsr falls back to a whip (webrtc) compatible video codec automatically
        if(strcmp(container, "whip") == 0)
            return container;

        if(strcmp(video_codec, "vp8") == 0 || strcmp(video_codec, "vp9") == 0) {
            if(strcmp(container, "webm") != 0 && strcmp(container, "matroska") != 0) {
                fprintf(stderr, "Warning: container '%s' is not compatible with video codec '%s', using webm container instead\n", container, video_codec);
                return "webm";
            }
        } else if(strcmp(container, "webm") == 0) {
            fprintf(stderr, "Warning: container webm is not compatible with video codec '%s', using mp4 container instead\n",  video_codec);
            return "mp4";
        }
        return container;
    }

    static void choose_video_codec_and_container_with_fallback(const char **video_codec, const char **container, const char **encoder) {
        *encoder = "gpu";
        if(strcmp(*video_codec, "h264_software") == 0) {
            *video_codec = "h264";
            *encoder = "cpu";
        }
        *container = change_container_if_codec_not_supported(*video_codec, *container);

        // if(record_options.enable_vulkan_video_encoding && strcmp(*encoder, "gpu") == 0) {
        //     if(strcmp(*video_codec, "auto") == 0)
        //         *video_codec = "h264_vulkan";
        //     else if(strcmp(*video_codec, "h264") == 0)
        //         *video_codec = "h264_vulkan";
        //     else if(strcmp(*video_codec, "hevc") == 0)
        //         *video_codec = "hevc_vulkan";
        //     else if(strcmp(*video_codec, "hevc_hdr") == 0)
        //         *video_codec = "hevc_hdr_vulkan";
        //     else if(strcmp(*video_codec, "hevc_10bit") == 0)
        //         *video_codec = "hevc_10bit_vulkan";
        //     else if(strcmp(*video_codec, "av1") == 0)
        //         *video_codec = "av1_vulkan";
        //     else if(strcmp(*video_codec, "av1_hdr") == 0)
        //         *video_codec = "av1_hdr_vulkan";
        //     else if(strcmp(*video_codec, "av1_10bit") == 0)
        //         *video_codec = "av1_10bit_vulkan";
        // }
    }

    static std::string get_framerate_mode_validate(const RecordOptions &record_options, const GsrInfo &gsr_info) {
        (void)gsr_info;
        std::string framerate_mode = record_options.framerate_mode;
        if(framerate_mode == "auto")
            framerate_mode = "vfr";
        return framerate_mode;
    }

    struct CameraAlignment {
        std::string halign;
        std::string valign;
        mgl::vec2i pos;
    };

    static CameraAlignment position_to_alignment(mgl::vec2i pos, mgl::vec2i size) {
        const mgl::vec2i pos_overflow = mgl::vec2i(100, 100) - (pos + size);
        if(pos_overflow.x < 0)
            pos.x += pos_overflow.x;
        if(pos_overflow.y < 0)
            pos.y += pos_overflow.y;

        if(pos.x < 0)
            pos.x = 0;
        if(pos.y < 0)
            pos.y = 0;

        CameraAlignment camera_alignment;
        const mgl::vec2i center = pos + size/2;

        if(center.x < 50) {
            camera_alignment.halign = "start";
            camera_alignment.pos.x = pos.x;
        } else {
            camera_alignment.halign = "end";
            camera_alignment.pos.x = -(100 - (pos.x + size.x));
        }

        if(center.y < 50) {
            camera_alignment.valign = "start";
            camera_alignment.pos.y = pos.y;
        } else {
            camera_alignment.valign = "end";
            camera_alignment.pos.y = -(100 - (pos.y + size.y));
        }

        return camera_alignment;
    }

    static std::string compose_capture_source_arg(const std::string &capture_target, const RecordOptions &record_options) {
        std::string capture_source_arg = capture_target;
#ifdef _WIN32
        // The UI uses "window:<hwnd>|<title>" as a human friendly id. sgsr.exe
        // expects "window:<hwnd>" (or a title), so drop the display suffix.
        if(starts_with(capture_source_arg, "window:")) {
            const size_t separator = capture_source_arg.find('|');
            if(separator != std::string::npos)
                capture_source_arg.erase(separator);
        }
#endif
        if(!record_options.webcam_source.empty()) {
            const mgl::vec2i webcam_size(record_options.webcam_width, record_options.webcam_height);
            const CameraAlignment camera_alignment = position_to_alignment(mgl::vec2i(record_options.webcam_x, record_options.webcam_y), webcam_size);

            capture_source_arg += "|" + record_options.webcam_source;
            capture_source_arg += ";halign=" + camera_alignment.halign;
            capture_source_arg += ";valign=" + camera_alignment.valign;
            capture_source_arg += ";x=" + std::to_string(camera_alignment.pos.x) + "%";
            capture_source_arg += ";y=" + std::to_string(camera_alignment.pos.y) + "%";
            capture_source_arg += ";width=" + std::to_string(webcam_size.x) + "%";
            capture_source_arg += ";height=" + std::to_string(webcam_size.y) + "%";
            capture_source_arg += ";pixfmt=" + record_options.webcam_video_format;
            capture_source_arg += ";camera_width=" + std::to_string(record_options.webcam_camera_width);
            capture_source_arg += ";camera_height=" + std::to_string(record_options.webcam_camera_height);
            capture_source_arg += ";camera_fps=" + std::to_string(record_options.webcam_camera_fps);
            if(record_options.webcam_flip_horizontally)
                capture_source_arg += ";hflip=true";
        }
        return capture_source_arg;
    }

    bool Overlay::on_press_start_replay(bool disable_notification, bool finished_selection, bool launched_manually) {
        if(region_selector->is_started())
            return false;

        switch(recording_status) {
            case RecordingStatus::NONE:
            case RecordingStatus::REPLAY:
                break;
            case RecordingStatus::RECORD:
                show_notification(TR("Unable to start replay when recording. Stop recording before starting replay."), notification_error_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), NotificationType::RECORD, nullptr, NotificationLevel::ERROR);
                return false;
            case RecordingStatus::STREAM:
                show_notification(TR("Unable to start replay when streaming. Stop streaming before starting replay."), notification_error_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), NotificationType::STREAM, nullptr, NotificationLevel::ERROR);
                return false;
        }

        update_upause_status();
        replay_launched_manually = launched_manually;
        replay_launched_once = true;

        if(gpu_screen_recorder_process > 0) {
            stop_gpu_screen_recorder_process();
            gpu_screen_recorder_process = -1;
            recording_status = RecordingStatus::NONE;
            replay_save_duration_min = 0;
            update_ui_replay_stopped();
            replay_launched_manually = false;

            if(led_indicator)
                led_indicator->set_led(false);

            // TODO: Show this with a slight delay to make sure it doesn't show up in the video
            if(!disable_notification && config.replay_config.record_options.show_notifications)
                show_notification(TR("Replay stopped"), notification_timeout_seconds, mgl::Color(255, 255, 255), get_color_theme().tint_color, NotificationType::REPLAY);

            return true;
        }

        close_gpu_screen_recorder_output();

        if(!finished_selection) {
            selected_window_target.clear();
#ifdef _WIN32
            replay_selected_capture_target.clear();
            replay_selected_capture_display_name.clear();

            // Show only on an explicit user activation (hotkey/UI/tray). Auto
            // startup/game-launch and post-save restarts keep the previous
            // target so they never interrupt the user with a dialog.
            if(config.replay_config.ask_capture_source_on_start && launched_manually) {
                HWND picker_owner = window ? (HWND)window->get_system_handle() : nullptr;
                std::optional<CaptureSourceSelection> source = show_capture_source_picker(picker_owner);
                if(!source) {
                    show_notification(TR("Instant Replay was canceled: no screen or window was selected."), notification_timeout_seconds, mgl::Color(255, 255, 255), get_color_theme().tint_color, NotificationType::REPLAY);
                    return false;
                }

                replay_selected_capture_target = source->target;
                replay_selected_capture_display_name = source->display_title;
                return on_press_start_replay(disable_notification, true, launched_manually);
            }
#endif
        }

        if(config.replay_config.record_options.record_area_option == "region" && !finished_selection) {
            start_region_capture = true;
            on_region_selected = [disable_notification, launched_manually, this]() {
                on_press_start_replay(disable_notification, true, launched_manually);
            };
            return false;
        }

        if(config.replay_config.record_options.record_area_option == "window" && !finished_selection) {
            start_window_capture = true;
            on_region_selected = [disable_notification, launched_manually, this]() {
                on_press_start_replay(disable_notification, true, launched_manually);
            };
            return false;
        }

        const SupportedCaptureOptions capture_options = get_supported_capture_options(gsr_info);
        std::string replay_area_option = config.replay_config.record_options.record_area_option;
#ifdef _WIN32
        const bool replay_target_from_picker = !replay_selected_capture_target.empty();
        if(replay_target_from_picker)
            replay_area_option = "picker";
        recording_capture_target = replay_target_from_picker
            ? replay_selected_capture_target
            : get_capture_target(replay_area_option, capture_options);
#else
        recording_capture_target = get_capture_target(replay_area_option, capture_options);
#endif
        if(!validate_capture_target(recording_capture_target, capture_options)) {
            char err_msg[256];
            snprintf(err_msg, sizeof(err_msg), TR("Failed to start replay, capture target \"%s\" is invalid. Please change capture target in settings"), recording_capture_target.c_str());
            show_notification(err_msg, notification_error_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), NotificationType::REPLAY, nullptr, NotificationLevel::ERROR);
            return false;
        }

        // TODO: Validate input, fallback to valid values
        const std::string video_bitrate = std::to_string(config.replay_config.record_options.video_bitrate);
        const std::vector<std::string> audio_tracks = create_audio_tracks_cli_args(config.replay_config.record_options.audio_tracks_list, gsr_info);
        const std::string framerate_mode = get_framerate_mode_validate(config.replay_config.record_options, gsr_info);
        const char *container = config.replay_config.container.c_str();
        const char *video_codec = config.replay_config.record_options.video_codec.c_str();
        const char *encoder = "gpu";
        choose_video_codec_and_container_with_fallback(&video_codec, &container, &encoder);

        char size[64];
        size[0] = '\0';
        if(replay_area_option == "focused")
            snprintf(size, sizeof(size), "%dx%d", (int)config.replay_config.record_options.record_area_width, (int)config.replay_config.record_options.record_area_height);

        if(replay_area_option != "focused" && config.replay_config.record_options.change_video_resolution)
            snprintf(size, sizeof(size), "%dx%d", (int)config.replay_config.record_options.video_width, (int)config.replay_config.record_options.video_height);

        ReplayRecorderArgsInput replay_args;
        replay_args.capture_source = compose_capture_source_arg(recording_capture_target, config.replay_config.record_options);
        replay_args.container = container;
        replay_args.audio_codec = config.replay_config.record_options.audio_codec;
        replay_args.color_range = config.replay_config.record_options.color_range;
        replay_args.pixel_format = config.replay_config.record_options.pixel_format;
        replay_args.framerate_mode = framerate_mode;
        replay_args.video_codec = video_codec;
        replay_args.encoder = encoder;
        replay_args.fps = config.replay_config.record_options.fps;
        replay_args.replay_time = config.replay_config.replay_time;
        replay_args.record_cursor = config.replay_config.record_options.record_cursor;
        replay_args.restart_replay_on_save = config.replay_config.restart_replay_on_save;
        replay_args.replay_storage = config.replay_config.replay_storage;
        replay_args.output_directory = config.replay_config.save_directory;
        replay_args.recording_output_directory = config.record_config.save_directory;

        replay_args.common.main_config = config.main_config;
        replay_args.common.record_options = config.replay_config.record_options;
        replay_args.common.record_options.record_area_option = replay_area_option;
        replay_args.common.audio_tracks = audio_tracks;
        replay_args.common.video_bitrate = video_bitrate;
        replay_args.common.resolution = size;

        if(replay_area_option == "region") {
            Region selected_region = region_selector ? region_selector->get_region_selection(wayland_dpy) : Region{};
            if(selected_region.size.x <= 32 && selected_region.size.y <= 32) {
                selected_region.size.x = 0;
                selected_region.size.y = 0;
            }
            char region_str[128];
            snprintf(region_str, sizeof(region_str), "%dx%d+%d+%d",
                selected_region.size.x, selected_region.size.y,
                selected_region.pos.x, selected_region.pos.y);
            replay_args.common.region_command = region_str;
        }

#ifdef _WIN32
        replay_args.common.ipc_path = ensure_gsr_ipc_socket_path();
#endif

        replay_restart_on_save = config.replay_config.restart_replay_on_save;
        recorder_arg_strings = build_replay_recorder_args(replay_args);
        std::vector<const char*> args;
        args.reserve(recorder_arg_strings.size() + 1);
        for(const std::string &arg : recorder_arg_strings)
            args.push_back(arg.c_str());
        args.push_back(nullptr);

        recording_capture_display_name = capture_target_get_notification_name(recording_capture_target.c_str(), false);
#ifdef _WIN32
        if(replay_target_from_picker && !replay_selected_capture_display_name.empty())
            recording_capture_display_name = replay_selected_capture_display_name;
#endif

        current_recording_config = config;

        gpu_screen_recorder_process = exec_program(args.data(), &gpu_screen_recorder_process_output_fd);
        if(gpu_screen_recorder_process == -1) {
            show_notification(TR("Failed to launch sgsr to start replay"), notification_error_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), NotificationType::REPLAY, nullptr, NotificationLevel::ERROR);
            return false;
        } else {
            recording_status = RecordingStatus::REPLAY;
            update_ui_replay_started();

            if(led_indicator && config.replay_config.record_options.use_led_indicator)
                led_indicator->set_led(true);
        }

        prepare_gsr_output_for_reading();

        // TODO: Start recording after this notification has disappeared to make sure it doesn't show up in the video.
        // Make clear to the user that the recording starts after the notification is gone.
        // Maybe have the option in notification to show timer until its getting hidden, then the notification can say:
        // Starting recording in 3...
        // 2...
        // 1...
        // TODO: Do not run this is a daemon. Instead get the pid and when launching another notification close the current notification
        // program and start another one. This can also be used to check when the notification has finished by checking with waitpid NOWAIT
        // to see when the program has exit.
        if(!disable_notification && config.replay_config.record_options.show_notifications) {
            char msg[256];
            snprintf(msg, sizeof(msg), TR("Started replaying %s"), recording_capture_display_name.c_str());
            show_notification(msg, short_notification_timeout_seconds, get_color_theme().tint_color, get_color_theme().tint_color, NotificationType::REPLAY, recording_capture_target.c_str());
        }

        // Always hide the overlay when starting replay so password/polkit (pkexec) dialogs
        // or portal window pickers never get trapped beneath an exclusive layer-shell window.
        hide_ui = true;

        // TODO: This will be incorrect if the user uses portal capture, as capture wont start until the user has
        // selected what to capture and accepted it.
        replay_duration_clock.restart();
        return true;
    }

    void Overlay::on_press_start_record(bool finished_selection, RecordForceType force_type) {
        if(region_selector->is_started())
            return;

        switch(recording_status) {
            case RecordingStatus::NONE:
            case RecordingStatus::RECORD:
                break;
            case RecordingStatus::REPLAY: {
                if(gpu_screen_recorder_process <= 0)
                    return;

                if(!replay_recording) {
                    if(config.record_config.record_options.show_notifications)
                        show_notification(TR("Started recording in the replay session"), short_notification_timeout_seconds, get_color_theme().tint_color, get_color_theme().tint_color, NotificationType::RECORD);
                    update_ui_recording_started();

                    // TODO: This will be incorrect if the user uses portal capture, as capture wont start until the user has
                    // selected what to capture and accepted it.
                    recording_duration_clock.restart();
                    update_upause_status();

                    if(led_indicator) {
                        if(config.record_config.record_options.use_led_indicator) {
                            if(!current_recording_config.replay_config.record_options.use_led_indicator)
                                led_indicator->set_led(true);
                            else
                                led_indicator->blink();
                        }
                    }
                }

                replay_recording = true;
#ifdef _WIN32
                send_gsr_ipc_command("start-replay-recording");
#else
                kill(gpu_screen_recorder_process, SIGRTMIN);
#endif
                return;
            }
            case RecordingStatus::STREAM: {
                if(gpu_screen_recorder_process <= 0)
                    return;

                if(!replay_recording) {
                    if(config.record_config.record_options.show_notifications)
                        show_notification(TR("Started recording in the streaming session"), short_notification_timeout_seconds, get_color_theme().tint_color, get_color_theme().tint_color, NotificationType::RECORD);
                    update_ui_recording_started();

                    // TODO: This will be incorrect if the user uses portal capture, as capture wont start until the user has
                    // selected what to capture and accepted it.
                    recording_duration_clock.restart();
                    update_upause_status();

                    if(led_indicator) {
                        if(config.record_config.record_options.use_led_indicator) {
                            if(!current_recording_config.streaming_config.record_options.use_led_indicator)
                                led_indicator->set_led(true);
                            else
                                led_indicator->blink();
                        }
                    }
                }

                replay_recording = true;
#ifdef _WIN32
                send_gsr_ipc_command("start-replay-recording");
#else
                kill(gpu_screen_recorder_process, SIGRTMIN);
#endif
                return;
            }
        }

        if(gpu_screen_recorder_process > 0) {
            const int exit_code = stop_gpu_screen_recorder_process();
            on_stop_recording(exit_code, record_filepath);

            gpu_screen_recorder_process = -1;
            recording_status = RecordingStatus::NONE;
            update_ui_recording_stopped();
            update_upause_status();
            record_filepath.clear();

            if(led_indicator)
                led_indicator->set_led(false);
            return;
        }

        close_gpu_screen_recorder_output();

        update_upause_status();

        std::string record_area_option;
        switch(force_type) {
            case RecordForceType::NONE:
                record_area_option = config.record_config.record_options.record_area_option;
                break;
            case RecordForceType::REGION:
                record_area_option = "region";
                break;
            case RecordForceType::WINDOW:
#ifdef _WIN32
                record_area_option = "window";
#else
                record_area_option = "portal";
#endif
                break;
        }

        if(!finished_selection)
            selected_window_target.clear();

        if(record_area_option == "region" && !finished_selection) {
            start_region_capture = true;
            on_region_selected = [this, force_type]() {
                on_press_start_record(true, force_type);
            };
            return;
        }

        if(record_area_option == "window" && !finished_selection) {
            start_window_capture = true;
            on_region_selected = [this, force_type]() {
                on_press_start_record(true, force_type);
            };
            return;
        }

        const SupportedCaptureOptions capture_options = get_supported_capture_options(gsr_info);
        recording_capture_target = get_capture_target(record_area_option, capture_options);
        recording_capture_display_name = capture_target_get_notification_name(recording_capture_target.c_str(), false);
        if(!validate_capture_target(record_area_option, capture_options)) {
            char err_msg[256];
            snprintf(err_msg, sizeof(err_msg), TR("Failed to start recording, capture target \"%s\" is invalid. Please change capture target in settings"), recording_capture_target.c_str());
            show_notification(err_msg, notification_error_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), NotificationType::RECORD, nullptr, NotificationLevel::ERROR);
            return;
        }

        record_filepath.clear();

        // TODO: Validate input, fallback to valid values
        const std::string fps = std::to_string(config.record_config.record_options.fps);
        const std::string video_bitrate = std::to_string(config.record_config.record_options.video_bitrate);
        const std::string output_file = config.record_config.save_directory + "/Video_" + get_date_str(false) + "." + container_to_file_extension(config.record_config.container.c_str());
        const std::vector<std::string> audio_tracks = create_audio_tracks_cli_args(config.record_config.record_options.audio_tracks_list, gsr_info);
        const std::string framerate_mode = get_framerate_mode_validate(config.record_config.record_options, gsr_info);
        const char *container = config.record_config.container.c_str();
        const char *video_codec = config.record_config.record_options.video_codec.c_str();
        const char *encoder = "gpu";
        choose_video_codec_and_container_with_fallback(&video_codec, &container, &encoder);

        char size[64];
        size[0] = '\0';
        if(record_area_option == "focused")
            snprintf(size, sizeof(size), "%dx%d", (int)config.record_config.record_options.record_area_width, (int)config.record_config.record_options.record_area_height);

        if(record_area_option != "focused" && config.record_config.record_options.change_video_resolution)
            snprintf(size, sizeof(size), "%dx%d", (int)config.record_config.record_options.video_width, (int)config.record_config.record_options.video_height);

        const std::string capture_source_arg = compose_capture_source_arg(recording_capture_target, config.record_config.record_options);

        std::vector<const char*> args = {
            "sgsr", "-w", capture_source_arg.c_str(),
            "-c", container,
            "-ac", config.record_config.record_options.audio_codec.c_str(),
            "-cursor", config.record_config.record_options.record_cursor ? "yes" : "no",
            "-cr", config.record_config.record_options.color_range.c_str(),
            "-pixfmt", config.record_config.record_options.pixel_format.c_str(),
            "-fm", framerate_mode.c_str(),
            "-k", video_codec,
            "-encoder", encoder,
            "-f", fps.c_str(),
            "-v", "no",
            "-fallback-cpu-encoding", "yes",
            "-o", output_file.c_str()
        };

        const std::string hotkey_window_capture_portal_session_token_filepath = get_config_dir() + "/sgsr-ui-window-capture-token";
        if(record_area_option == "portal" && force_type == RecordForceType::WINDOW) {
            args.push_back("-portal-session-token-filepath");
            args.push_back(hotkey_window_capture_portal_session_token_filepath.c_str());
        }
        // Always hide the overlay when starting recording so password/polkit dialogs never get trapped
        hide_ui = true;

        char region_str[128];
        add_common_gpu_screen_recorder_args(args, config.main_config, config.record_config.record_options, audio_tracks, video_bitrate, size, region_str, sizeof(region_str), record_area_option, force_type);

        args.push_back(nullptr);

        current_recording_config = config;

        record_filepath = output_file;
        gpu_screen_recorder_process = exec_program(args.data(), &gpu_screen_recorder_process_output_fd);
        if(gpu_screen_recorder_process == -1) {
            show_notification(TR("Failed to launch sgsr to start recording"), notification_error_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), NotificationType::RECORD, nullptr, NotificationLevel::ERROR);
            return;
        } else {
            recording_status = RecordingStatus::RECORD;
            update_ui_recording_started();

            if(led_indicator && config.record_config.record_options.use_led_indicator)
                led_indicator->set_led(true);
        }

        prepare_gsr_output_for_reading();

        // TODO: Start recording after this notification has disappeared to make sure it doesn't show up in the video.
        // Make clear to the user that the recording starts after the notification is gone.
        // Maybe have the option in notification to show timer until its getting hidden, then the notification can say:
        // Starting recording in 3...
        // 2...
        // 1...
        if(config.record_config.record_options.show_notifications) {
            char msg[256];
            snprintf(msg, sizeof(msg), TR("Started recording %s"), capture_target_get_notification_name(recording_capture_target.c_str(), false).c_str());
            show_notification(msg, short_notification_timeout_seconds, get_color_theme().tint_color, get_color_theme().tint_color, NotificationType::RECORD, recording_capture_target.c_str());
        }

        // TODO: This will be incorrect if the user uses portal capture, as capture wont start until the user has
        // selected what to capture and accepted it.
        recording_duration_clock.restart();
    }

    static bool host_is_numeric_ipv4(const std::string &host) {
        if(host.empty())
            return false;

        for(char c : host) {
            if((c < '0' || c > '9') && c != '.')
                return false;
        }
        return true;
    }

    /* |url| is expected to not have a scheme (http:// or https://) prefix */
    static bool url_is_local_address(const std::string &url) {
        // The authority is everything before the first path/query/fragment separator
        std::string authority = url;
        const size_t path_index = authority.find_first_of("/?#");
        if(path_index != std::string::npos)
            authority = authority.substr(0, path_index);

        // Reject userinfo: in "localhost:@example.com/x" the real host is example.com (everything before the '@' is userinfo).
        // Whip endpoint urls never contain userinfo
        if(authority.find('@') != std::string::npos)
            return false;

        if(strncmp(authority.c_str(), "[::1]", 5) == 0)
            return authority.size() == 5 || authority[5] == ':';

        std::string host = authority;
        const size_t port_index = host.find(':');
        if(port_index != std::string::npos)
            host = host.substr(0, port_index);

        // The numeric check makes sure a hostname such as 127.malicious.example doesn't pass as a loopback address
        return host == "localhost" || (host_is_numeric_ipv4(host) && strncmp(host.c_str(), "127.", 4) == 0);
    }

    static std::string streaming_get_url(const Config &config) {
        std::string url;
        fprintf(stderr, "streaming service: %s\n", config.streaming_config.streaming_service.c_str());
        if(config.streaming_config.streaming_service == "twitch") {
            url += "rtmp://live.twitch.tv/app/";
            url += config.streaming_config.twitch.stream_key;
        } else if(config.streaming_config.streaming_service == "youtube") {
            url += "rtmp://a.rtmp.youtube.com/live2/";
            url += config.streaming_config.youtube.stream_key;
        } else if(config.streaming_config.streaming_service == "rumble") {
            url += "rtmp://rtmp.rumble.com/live/";
            url += config.streaming_config.rumble.stream_key;
        } else if(config.streaming_config.streaming_service == "kick") {
            url += config.streaming_config.kick.stream_url;
            if(!url.empty() && url.back() != '/')
                url += "/";
            url += "app/";
            url += config.streaming_config.kick.stream_key;
        } else if(config.streaming_config.streaming_service == "whip") {
            url = config.streaming_config.whip.url;
            if(url.size() >= 7 && strncmp(url.c_str(), "http://", 7) == 0)
            {}
            else if(url.size() >= 8 && strncmp(url.c_str(), "https://", 8) == 0)
            {}
            else if(url_is_local_address(url))
                url = "http://" + url;
        } else if(config.streaming_config.streaming_service == "custom") {
            url = config.streaming_config.custom.url;
            if(url.size() >= 7 && strncmp(url.c_str(), "rtmp://", 7) == 0)
            {}
            else if(url.size() >= 8 && strncmp(url.c_str(), "rtmps://", 8) == 0)
            {}
            else if(url.size() >= 7 && strncmp(url.c_str(), "rtsp://", 7) == 0)
            {}
            else if(url.size() >= 6 && strncmp(url.c_str(), "srt://", 6) == 0)
            {}
            else if(url.size() >= 7 && strncmp(url.c_str(), "http://", 7) == 0)
            {}
            else if(url.size() >= 8 && strncmp(url.c_str(), "https://", 8) == 0)
            {}
            else if(url.size() >= 6 && strncmp(url.c_str(), "tcp://", 6) == 0)
            {}
            else if(url.size() >= 6 && strncmp(url.c_str(), "udp://", 6) == 0)
            {}
            else
                url = "rtmp://" + url;

            if(!url.empty() && url.back() != '/' && url.back() != '=' && !config.streaming_config.custom.key.empty())
                url += "/";

            url += config.streaming_config.custom.key;
        }
        return url;
    }

    void Overlay::on_press_start_stream(bool finished_selection) {
        if(region_selector->is_started())
            return;

        switch(recording_status) {
            case RecordingStatus::NONE:
            case RecordingStatus::STREAM:
                break;
            case RecordingStatus::REPLAY:
                show_notification(TR("Unable to start streaming when replay is turned on. Turn off replay before starting streaming."), notification_error_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), NotificationType::REPLAY, nullptr, NotificationLevel::ERROR);
                return;
            case RecordingStatus::RECORD:
                show_notification(TR("Unable to start streaming when recording. Stop recording before starting streaming."), notification_error_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), NotificationType::RECORD, nullptr, NotificationLevel::ERROR);
                return;
        }

        update_upause_status();

        if(gpu_screen_recorder_process > 0) {
            stop_gpu_screen_recorder_process();
            gpu_screen_recorder_process = -1;
            recording_status = RecordingStatus::NONE;
            update_ui_streaming_stopped();

            if(led_indicator)
                led_indicator->set_led(false);

            // TODO: Show this with a slight delay to make sure it doesn't show up in the video
            if(config.streaming_config.record_options.show_notifications)
                show_notification(TR("Streaming has stopped"), notification_timeout_seconds, mgl::Color(255, 255, 255), get_color_theme().tint_color, NotificationType::STREAM);
            return;
        }

        close_gpu_screen_recorder_output();

        if(config.streaming_config.record_options.record_area_option == "region" && !finished_selection) {
            start_region_capture = true;
            on_region_selected = [this]() {
                on_press_start_stream(true);
            };
            return;
        }

#ifndef _WIN32
        if(config.streaming_config.record_options.record_area_option == "window" && !finished_selection) {
            start_window_capture = true;
            on_region_selected = [this]() {
                on_press_start_stream(true);
            };
            return;
        }
#endif

        const SupportedCaptureOptions capture_options = get_supported_capture_options(gsr_info);
        recording_capture_target = get_capture_target(config.streaming_config.record_options.record_area_option, capture_options);
        recording_capture_display_name = capture_target_get_notification_name(recording_capture_target.c_str(), false);
        if(!validate_capture_target(config.streaming_config.record_options.record_area_option, capture_options)) {
            char err_msg[256];
            snprintf(err_msg, sizeof(err_msg), TR("Failed to start streaming, capture target \"%s\" is invalid. Please change capture target in settings"), recording_capture_target.c_str());
            show_notification(err_msg, notification_error_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), NotificationType::STREAM, nullptr, NotificationLevel::ERROR);
            return;
        }

        if(config.streaming_config.streaming_service == "whip") {
            if(!gsr_info.supported_containers.whip) {
                show_notification(TR("Failed to start streaming, WHIP streaming requires GPU Screen Recorder built with FFmpeg 8.0 or later"), notification_error_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), NotificationType::STREAM, nullptr, NotificationLevel::ERROR);
                return;
            }

            const std::string &whip_url = config.streaming_config.whip.url;
            if(whip_url.empty()) {
                show_notification(TR("Failed to start streaming, the WHIP stream URL is empty. Please set a stream URL in settings"), notification_error_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), NotificationType::STREAM, nullptr, NotificationLevel::ERROR);
                return;
            }

            const bool has_scheme = (whip_url.size() >= 7 && strncmp(whip_url.c_str(), "http://", 7) == 0) || (whip_url.size() >= 8 && strncmp(whip_url.c_str(), "https://", 8) == 0);
            // Dont assume a scheme for remote hosts. Assuming https:// breaks plain http servers (like mediamtx on a lan machine)
            // while assuming http:// would silently send the bearer token unencrypted
            if(!has_scheme && !url_is_local_address(whip_url)) {
                show_notification(TR("Failed to start streaming, the WHIP stream URL should start with http:// or https://"), notification_error_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), NotificationType::STREAM, nullptr, NotificationLevel::ERROR);
                return;
            }
        }

        // TODO: Validate input, fallback to valid values
        const std::string fps = std::to_string(config.streaming_config.record_options.fps);
        const std::string video_bitrate = std::to_string(config.streaming_config.record_options.video_bitrate);
        std::vector<std::string> audio_tracks = create_audio_tracks_cli_args(config.streaming_config.record_options.audio_tracks_list, gsr_info);
        // This isn't possible unless the user modified the config file manually,
        // But we check it anyways as streaming on some sites can fail if there is more than one audio track
        if(audio_tracks.size() > 1)
            audio_tracks.resize(1);
        const std::string framerate_mode = get_framerate_mode_validate(config.streaming_config.record_options, gsr_info);
        const char *container = "flv";
        if(config.streaming_config.streaming_service == "custom")
            container = config.streaming_config.custom.container.c_str();
        else if(config.streaming_config.streaming_service == "whip")
            container = "whip";
        const char *video_codec = config.streaming_config.record_options.video_codec.c_str();
        const char *encoder = "gpu";
        choose_video_codec_and_container_with_fallback(&video_codec, &container, &encoder);

        const std::string url = streaming_get_url(config);
        if(config.streaming_config.streaming_service == "rumble" || config.streaming_config.streaming_service == "kick") {
            fprintf(stderr, "Info: forcing video codec to h264 as rumble/kick supports only h264\n");
            video_codec = "h264"; // TODO: Vulkan
        } else if(config.streaming_config.streaming_service == "whip") {
            fprintf(stderr, "Info: forcing video codec to h264 as whip (webrtc) in ffmpeg supports only h264\n");
            video_codec = "h264"; // TODO: Vulkan
        }

        const char *audio_codec = config.streaming_config.record_options.audio_codec.c_str();
        if(config.streaming_config.streaming_service == "whip")
            audio_codec = "opus"; // Whip (webrtc) only supports the opus audio codec

        char size[64];
        size[0] = '\0';
        if(config.streaming_config.record_options.record_area_option == "focused")
            snprintf(size, sizeof(size), "%dx%d", (int)config.streaming_config.record_options.record_area_width, (int)config.streaming_config.record_options.record_area_height);

        if(config.streaming_config.record_options.record_area_option != "focused" && config.streaming_config.record_options.change_video_resolution)
            snprintf(size, sizeof(size), "%dx%d", (int)config.streaming_config.record_options.video_width, (int)config.streaming_config.record_options.video_height);

        const std::string capture_source_arg = compose_capture_source_arg(recording_capture_target, config.streaming_config.record_options);

        std::vector<const char*> args = {
            "sgsr", "-w", capture_source_arg.c_str(),
            "-c", container,
            "-ac", audio_codec,
            "-cursor", config.streaming_config.record_options.record_cursor ? "yes" : "no",
            "-cr", config.streaming_config.record_options.color_range.c_str(),
            "-pixfmt", config.streaming_config.record_options.pixel_format.c_str(),
            "-fm", framerate_mode.c_str(),
            "-k", video_codec,
            "-encoder", encoder,
            "-f", fps.c_str(),
            "-v", "no",
            "-fallback-cpu-encoding", "yes",
            "-o", url.c_str()
        };

        char region_str[128];
        add_common_gpu_screen_recorder_args(args, config.main_config, config.streaming_config.record_options, audio_tracks, video_bitrate, size, region_str, sizeof(region_str), config.streaming_config.record_options.record_area_option);

        args.push_back("-ro");
        args.push_back(config.record_config.save_directory.c_str());

        args.push_back(nullptr);

        current_recording_config = config;

        // The bearer token is passed to sgsr in an environment variable instead of as a command line argument
        // to make sure the token isn't visible to other processes in the process list.
        // It's set before exec_program so the child inherits it and it's removed from this process again right after
        const bool pass_whip_token = config.streaming_config.streaming_service == "whip" && !config.streaming_config.whip.bearer_token.empty();
        if(pass_whip_token)
            setenv("GSR_AUTH", config.streaming_config.whip.bearer_token.c_str(), 1);

        gpu_screen_recorder_process = exec_program(args.data(), &gpu_screen_recorder_process_output_fd);

        if(pass_whip_token)
            unsetenv("GSR_AUTH");

        if(gpu_screen_recorder_process == -1) {
            show_notification(TR("Failed to launch sgsr to start streaming"), notification_error_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), NotificationType::STREAM, nullptr, NotificationLevel::ERROR);
            return;
        } else {
            recording_status = RecordingStatus::STREAM;
            streaming_duration_clock.restart();
            update_ui_streaming_started();

            if(led_indicator && config.streaming_config.record_options.use_led_indicator)
                led_indicator->set_led(true);
        }

        prepare_gsr_output_for_reading();

        // TODO: Start recording after this notification has disappeared to make sure it doesn't show up in the video.
        // Make clear to the user that the recording starts after the notification is gone.
        // Maybe have the option in notification to show timer until its getting hidden, then the notification can say:
        // Starting recording in 3...
        // 2...
        // 1...
        // TODO: Do not run this is a daemon. Instead get the pid and when launching another notification close the current notification
        // program and start another one. This can also be used to check when the notification has finished by checking with waitpid NOWAIT
        // to see when the program has exit.
        if(config.streaming_config.record_options.show_notifications) {
            char msg[256];
            snprintf(msg, sizeof(msg), TR("Started streaming %s"), capture_target_get_notification_name(recording_capture_target.c_str(), false).c_str());
            show_notification(msg, short_notification_timeout_seconds, get_color_theme().tint_color, get_color_theme().tint_color, NotificationType::STREAM, recording_capture_target.c_str());
        }

        if(config.streaming_config.record_options.record_area_option == "portal")
            hide_ui = true;
    }

    void Overlay::on_press_take_screenshot(bool finished_selection, ScreenshotForceType force_type) {
        if(region_selector->is_started())
            return;

        if(gpu_screen_recorder_screenshot_process > 0) {
            fprintf(stderr, "Error: failed to take screenshot, another screenshot is currently being saved\n");
            return;
        }

        std::string record_area_option;
        switch(force_type) {
            case ScreenshotForceType::NONE:
                record_area_option = config.screenshot_config.record_area_option;
                break;
            case ScreenshotForceType::REGION:
                record_area_option = "region";
                break;
            case ScreenshotForceType::WINDOW:
#ifdef _WIN32
                record_area_option = "region";
#else
                record_area_option = "portal";
#endif
                break;
        }

        if(!finished_selection)
            selected_window_target.clear();

        if(record_area_option == "region" && !finished_selection) {
            start_region_capture = true;
            on_region_selected = [this, force_type]() {
                on_press_take_screenshot(true, force_type);
            };
            return;
        }

        if(record_area_option == "window" && !finished_selection) {
            start_window_capture = true;
            on_region_selected = [this, force_type]() {
                on_press_take_screenshot(true, force_type);
            };
            return;
        }

        const SupportedCaptureOptions capture_options = get_supported_capture_options(gsr_info);
        screenshot_capture_target = get_capture_target(record_area_option, capture_options);
        if(!validate_capture_target(record_area_option, capture_options)) {
            char err_msg[256];
            snprintf(err_msg, sizeof(err_msg), TR("Failed to take a screenshot, capture target \"%s\" is invalid. Please change capture target in settings"), screenshot_capture_target.c_str());
            show_notification(err_msg, notification_error_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), NotificationType::SCREENSHOT, nullptr, NotificationLevel::ERROR);
            return;
        }

        // TODO: Validate input, fallback to valid values
#ifdef _WIN32
        if(starts_with(screenshot_capture_target, "window:")) {
            const size_t separator = screenshot_capture_target.find('|');
            if(separator != std::string::npos)
                screenshot_capture_target.erase(separator);
        }
#endif

        std::string output_file;
        if(config.screenshot_config.save_screenshot_to_disk)
            output_file = config.screenshot_config.save_directory + "/Screenshot_" + get_date_str(false) + "." + config.screenshot_config.image_format; // TODO: Validate image format 
        else {
#ifdef _WIN32
            std::error_code ec;
            std::string temp_dir = std::filesystem::temp_directory_path(ec).u8string();
            if(ec || temp_dir.empty())
                temp_dir = get_cache_dir();
            output_file = temp_dir + "/gsr_ui_clipboard_screenshot." + config.screenshot_config.image_format;
#else
            output_file = "/tmp/gsr_ui_clipboard_screenshot." + config.screenshot_config.image_format;
#endif
        }

        const bool capture_cursor = force_type == ScreenshotForceType::NONE && config.screenshot_config.record_cursor;

        ScreenshotArgsInput screenshot_args_input;
        screenshot_args_input.capture_target = screenshot_capture_target;
        screenshot_args_input.image_quality = config.screenshot_config.image_quality;
        screenshot_args_input.output_file = output_file;
        screenshot_args_input.image_width = config.screenshot_config.image_width;
        screenshot_args_input.image_height = config.screenshot_config.image_height;
        screenshot_args_input.change_image_resolution = config.screenshot_config.change_image_resolution;
        screenshot_args_input.record_cursor = capture_cursor;
        screenshot_args_input.scaler_mode = config.screenshot_config.scaler_mode;
        screenshot_args_input.cas_sharpness = config.screenshot_config.cas_sharpness;
        screenshot_args_input.restore_portal_session = force_type != ScreenshotForceType::WINDOW;

        const std::vector<std::string> screenshot_arg_strings = build_screenshot_recorder_args(screenshot_args_input);
        std::vector<const char*> args;
        args.reserve(screenshot_arg_strings.size() + 8);
        for(const std::string &arg : screenshot_arg_strings)
            args.push_back(arg.c_str());

        const std::string hotkey_window_capture_portal_session_token_filepath = get_config_dir() + "/sgsr-ui-window-capture-token";
        if(record_area_option == "portal" && force_type == ScreenshotForceType::WINDOW) {
            args.push_back("-portal-session-token-filepath");
            args.push_back(hotkey_window_capture_portal_session_token_filepath.c_str());
        }
        // Always hide overlay for screenshot so it doesn't appear in the captured image
        hide_ui = true;

        char region_str[128];
        if(record_area_option == "region")
            add_region_command(args, region_str, sizeof(region_str));

        args.push_back(nullptr);

        if(clipboard)
            clipboard->set_current_file("", Clipboard::FileType::JPG);

        screenshot_filepath = output_file;
        gpu_screen_recorder_screenshot_process = exec_program(args.data(), nullptr);
        if(gpu_screen_recorder_screenshot_process == -1) {
            show_notification(TR("Failed to launch sgsr to take a screenshot"), notification_error_timeout_seconds, mgl::Color(255, 0, 0), mgl::Color(255, 0, 0), NotificationType::SCREENSHOT, nullptr, NotificationLevel::ERROR);
        }
    }
}
