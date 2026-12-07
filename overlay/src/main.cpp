#include "../include/GsrInfo.hpp"
#include "../include/Overlay.hpp"
#include "../include/NotificationPopup.hpp"
#include "../include/TrayIcon.hpp"
#include "../include/Utils.hpp"
#include "../include/gui/Utils.hpp"
#include "../include/Process.hpp"
#include "../include/Rpc.hpp"
#include "../include/Theme.hpp"
#include "../include/Tray/Tray.hpp"
#include "../include/Translation.hpp"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h> // getenv
#include <string.h>
#include <limits.h>
#include <locale.h> // setlocale

#ifdef _WIN32
#include "../include/Win32Compat.hpp"
#else
#include "../include/WaylandHostBridge.hpp"
#include <wayland-client.h>
#include <malloc.h>
#include <unistd.h>
#endif

#include <mglpp/mglpp.hpp>
#include <mglpp/system/Clock.hpp>

// TODO: Make keyboard/controller controllable for steam deck (and other controllers).
// TODO: Make sure the overlay always stays on top. Test with starting the overlay and then opening youtube in fullscreen.
//       This is done in Overlay::force_window_on_top, but it's not called right now. It cant be used because the overlay will be on top of
//       notifications.

extern "C" {
#include <mgl/mgl.h>
}

static sig_atomic_t running = 1;
static sig_atomic_t killed = 0;
static void sigint_handler(int signal) {
    (void)signal;
    killed = 1;
    running = 0;
}

static void signal_ignore(int) {

}

static void set_display_server_environment_variables() {
#ifndef _WIN32
    // Some users dont have properly setup environments (no display manager that does systemctl --user import-environment WAYLAND_DISPLAY)
    const char *wayland_display = getenv("WAYLAND_DISPLAY");
    if(!wayland_display) {
        wayland_display = "wayland-0";
        setenv("WAYLAND_DISPLAY", wayland_display, true);
    }
#endif
}

static void show_standalone_wayland_notification(const std::string &icon_path, const char *text, bool rounded_corners) {
#ifdef _WIN32
    gsr::NotificationPopup popup(nullptr);
    gsr::NotificationPopupOptions opts;
    opts.title = "SourisGSR";
    opts.message = text ? text : "";
    opts.icon_path = icon_path;
    opts.accent_color = mgl::Color(255, 0, 0);
    opts.timeout_seconds = 5.0;
    opts.rounded_corners = rounded_corners;
    opts.tint_icon = false;
    if(!popup.show(opts)) {
        fprintf(stderr, "Notification: %s\n", text ? text : "");
        return;
    }

    while(popup.is_visible()) {
        popup.update();
        Sleep(16);
    }
#else
    struct wl_display *dpy = gsr::wayland_connect_to_host();
    if(!dpy) {
        fprintf(stderr, "Notification: %s\n", text);
        return;
    }

    gsr::NotificationPopup popup(dpy);
    gsr::NotificationPopupOptions opts;
    opts.title = "SourisGSR";
    opts.message = text;
    opts.icon_path = icon_path;
    opts.accent_color = mgl::Color(255, 0, 0);
    opts.timeout_seconds = 5.0;
    opts.rounded_corners = rounded_corners;
    opts.tint_icon = false;
    if(popup.show(opts)) {
        while(popup.is_visible()) {
            wl_display_dispatch_pending(dpy);
            popup.update();
            usleep(16 * 1000);
        }
    }
    wl_display_disconnect(dpy);
#endif
}

static std::string get_recording_status_text(const gsr::Overlay *overlay) {
    std::string result;
    const auto append_status = [&result](const char *status) {
        if(!result.empty())
            result += ' ';
        result += status;
    };

    const gsr::RecordingStatus recording_status = overlay->get_recording_status();
    if(recording_status == gsr::RecordingStatus::REPLAY)
        append_status("replay");
    if(overlay->is_recording())
        append_status("record");
    if(recording_status == gsr::RecordingStatus::STREAM)
        append_status("stream");

    if(result.empty())
        result = "idle";

    result += '\n';
    return result;
}

static void rpc_add_commands(gsr::Rpc *rpc, gsr::Overlay *overlay) {
    const std::pair<const char*, std::function<void()>> commands[] = {
        { "show_ui",                [overlay]() { overlay->show(); } },
        { "toggle-show",            [overlay]() { overlay->toggle_show(); } },
        { "toggle-record",          [overlay]() { overlay->toggle_record(gsr::RecordForceType::NONE); } },
        { "start-record",           [overlay]() { overlay->start_record(); } },
        { "stop-record",            [overlay]() { overlay->stop_record(); } },
        { "toggle-pause",           [overlay]() { overlay->toggle_pause(); } },
        { "toggle-record-region",   [overlay]() { overlay->toggle_record(gsr::RecordForceType::REGION); } },
        { "toggle-record-window",   [overlay]() { overlay->toggle_record(gsr::RecordForceType::WINDOW); } },
        { "toggle-stream",          [overlay]() { overlay->toggle_stream(); } },
        { "start-stream",           [overlay]() { overlay->start_stream(); } },
        { "stop-stream",            [overlay]() { overlay->stop_stream(); } },
        { "toggle-replay",          [overlay]() { overlay->toggle_replay(); } },
        { "start-replay",           [overlay]() { overlay->start_replay(); } },
        { "stop-replay",            [overlay]() { overlay->stop_replay(); } },
        { "replay-save",            [overlay]() { overlay->save_replay(); } },
        { "replay-save-1-min",      [overlay]() { overlay->save_replay_1_min(); } },
        { "replay-save-10-min",     [overlay]() { overlay->save_replay_10_min(); } },
        { "take-screenshot",        [overlay]() { overlay->take_screenshot(); } },
        { "take-screenshot-region", [overlay]() { overlay->take_screenshot_region(); } },
        { "take-screenshot-window", [overlay]() { overlay->take_screenshot_window(); } },
        { "reload-config",            [overlay]() { overlay->reload_config(); } },
        { "quit",                     [overlay]() {
            overlay->stop_record();
            overlay->stop_replay();
            overlay->stop_stream();
            overlay->exit("exit");
        } },
    };

    for(const auto &[command_name, command] : commands) {
        rpc->add_handler(command_name, [command](const std::string &name) {
            fprintf(stderr, "rpc command executed: %s\n", name.c_str());
            command();
            return std::string();
        });
    }

    rpc->add_handler("recording-status", [overlay](const std::string&) {
        return get_recording_status_text(overlay);
    });
}


static gsr::TrayState get_tray_icon(const gsr::Overlay *overlay) {
    if(overlay->is_recording_paused())
        return gsr::TrayState::PAUSED;
    else if(overlay->get_recording_status() != gsr::RecordingStatus::NONE)
        return gsr::TrayState::RECORDING;
    else
        return gsr::TrayState::IDLE;
}

static void usage() {
    printf("usage: sgsr-ui [action]\n");
    printf("OPTIONS:\n");
    printf("  action  The launch action. Should be either \"launch-show\", \"launch-hide\", \"launch-hide-announce\" or \"launch-daemon\". Optional, defaults to \"launch-hide\".\n");
    printf("          If \"launch-show\" is used then the program starts and the UI is immediately opened and can be shown/hidden with Alt+Z.\n");
    printf("          If \"launch-hide\" is used then the program starts but the UI is not opened until Alt+Z is pressed. The UI will be opened if the program is already running in another process.\n");
    printf("          If \"launch-hide-announce\" is used then the program starts but the UI is not opened until Alt+Z is pressed and a notification tells the user to press Alt+Z. The UI will be opened if the program is already running in another process.\n");
    printf("          If \"launch-daemon\" is used then the program starts but the UI is not opened until Alt+Z is pressed. The UI will not be opened if the program is already running in another process.\n");
    exit(1);
}

enum class LaunchAction {
    LAUNCH_SHOW,
    LAUNCH_HIDE,
    LAUNCH_HIDE_ANNOUNCE,
    LAUNCH_DAEMON,
    INSTALL_STARTUP
};

int main(int argc, char **argv) {
    setlocale(LC_ALL, "C"); // Sigh... stupid C
#ifdef __GLIBC__
    mallopt(M_MMAP_THRESHOLD, 65536);
#endif

#ifdef _WIN32
    const std::string exe_directory = gsr::get_executable_directory();
    const std::string resources_candidates[] = {
        exe_directory + "/",
        exe_directory + "/resources/",
        exe_directory + "/../share/sgsr-ui/",
        "./",
    };
    std::string resources_path = exe_directory + "/";
    // Pick the first directory that contains the images folder.
    for(const std::string &candidate : resources_candidates) {
        std::string probe = candidate + "images/sourisgsr_logo.png";
        FILE *probe_file = fopen(probe.c_str(), "rb");
        if(probe_file) {
            fclose(probe_file);
            resources_path = candidate;
            break;
        }
    }
    gsr::set_runtime_paths(resources_path, exe_directory);
#else
    std::string resources_path;
    if(access("sibs-build/linux_x86_64/debug/sgsr-ui", F_OK) == 0) {
        resources_path = "./";
    } else {
#ifdef GSR_UI_RESOURCES_PATH
        resources_path = GSR_UI_RESOURCES_PATH "/";
#else
        resources_path = "/usr/share/sgsr-ui/";
#endif
    }
#endif

    std::optional<gsr::Config> config = read_config(gsr::SupportedCaptureOptions{});
    gsr::Translation::instance().init((resources_path + "translations/").c_str(), config.has_value() ? config.value().main_config.language.c_str() : nullptr);

#ifndef _WIN32
    if(geteuid() == 0) {
        fprintf(stderr, "Error: don't run sgsr-ui as the root user\n");
        return 1;
    }
#endif

    LaunchAction launch_action = LaunchAction::LAUNCH_HIDE;
    if(argc == 1) {
        launch_action = LaunchAction::LAUNCH_HIDE;
    } else if(argc == 2) {
        const char *launch_action_opt = argv[1];
        if(strcmp(launch_action_opt, "launch-show") == 0) {
            launch_action = LaunchAction::LAUNCH_SHOW;
        } else if(strcmp(launch_action_opt, "launch-hide") == 0) {
            launch_action = LaunchAction::LAUNCH_HIDE;
        } else if(strcmp(launch_action_opt, "launch-hide-announce") == 0) {
            launch_action = LaunchAction::LAUNCH_HIDE_ANNOUNCE;
        } else if(strcmp(launch_action_opt, "launch-daemon") == 0) {
            launch_action = LaunchAction::LAUNCH_DAEMON;
        } else if(strcmp(launch_action_opt, "install-startup") == 0) {
            launch_action = LaunchAction::INSTALL_STARTUP;
        } else {
            printf("error: invalid action \"%s\", expected \"launch-show\", \"launch-hide\", \"launch-hide-announce\" or \"launch-daemon\".\n", launch_action_opt);
            usage();
        }
    } else {
        usage();
    }

    if(launch_action == LaunchAction::INSTALL_STARTUP)
        return gsr::set_xdg_autostart(true);

    set_display_server_environment_variables();

    const std::string gsr_icon_path = resources_path + "images/sourisgsr_logo.png";
    const bool rounded_corners = !config.has_value() || config.value().main_config.rounded_corners;
    std::string show_hide_hotkey_str = "Alt+Z";
    if(config.has_value())
        show_hide_hotkey_str = config.value().main_config.show_hide_hotkey.to_string(true, true);

    auto rpc = std::make_unique<gsr::Rpc>();
    const gsr::RpcOpenResult rpc_open_result = rpc->open("sgsr-ui");

    if(rpc_open_result == gsr::RpcOpenResult::OK) {
        if(launch_action == LaunchAction::LAUNCH_DAEMON)
            return 0;

        if(rpc->write("show_ui\n", 8)) {
            fprintf(stderr, "Error: another instance of sgsr-ui is already running, opening that one instead\n");
        } else {
            fprintf(stderr, "Error: failed to send command to running sgsr-ui instance, user will have to open the UI manually with %s\n", show_hide_hotkey_str.c_str());
            const std::string msg = TRF("Another instance of GPU Screen Recorder UI is already running. Press %s to open the UI.", show_hide_hotkey_str.c_str());
            show_standalone_wayland_notification(gsr_icon_path, msg.c_str(), rounded_corners);
        }
        return 1;
    } else if(rpc_open_result == gsr::RpcOpenResult::NOT_RESPONDING) {
        fprintf(stderr, "Error: another instance of gsr-ui is already running but it's not responding\n");
        return 1;
    }

    if(!rpc->create("sgsr-ui"))
        fprintf(stderr, "Error: Failed to create rpc\n");

    // Registered as early as possible, KDE Plasma shows its own tray item for flatpak applications without windows or a tray item
    auto tray = std::make_unique<gsr::Tray>();
    tray->init(resources_path, !config.has_value() || config.value().main_config.show_tray_icon);

    if(gsr::pidof("sgsr", -1) != -1) {
        show_standalone_wayland_notification(
            gsr_icon_path,
            TR("GPU Screen Recorder is already running in another process. Please close it before using GPU Screen Recorder UI."),
            rounded_corners);
    }

#ifdef _WIN32
    struct wl_display *wayland_dpy = nullptr;
    const int mgl_init_result = mgl_init(MGL_WINDOW_SYSTEM_NATIVE);
    if(mgl_init_result != 0) {
        fprintf(stderr, "Error: failed to initialize mgl on Windows\n");
        return 1;
    }
#else
    // Open the Wayland display ourselves (so we can route through the flatpak
    // host bridge) and lend it to mgl. Owned and disconnected by main(), see
    // the bottom of this function.
    struct wl_display *wayland_dpy = gsr::wayland_connect_to_host();
    const int mgl_init_result = wayland_dpy
        ? mgl_init_with_wayland_display(wayland_dpy)
        : mgl_init(MGL_WINDOW_SYSTEM_WAYLAND);
    if(mgl_init_result != 0) {
        fprintf(stderr, "Error: failed to initialize mgl. Failed to connect to the Wayland server or set up opengl\n");
        if(wayland_dpy)
            wl_display_disconnect(wayland_dpy);
        return 1;
    }

    // Stop nvidia driver from buffering frames
    setenv("__GL_MaxFramesAllowed", "1", true);
    // If this is set to 1 then cuGraphicsGLRegisterImage will fail for egl context with error: invalid OpenGL or DirectX context,
    // so we overwrite it
    setenv("__GL_THREADED_OPTIMIZATIONS", "0", true);
    // Some people set this to force all applications to vsync on nvidia, but this makes eglSwapBuffers never return.
    unsetenv("__GL_SYNC_TO_VBLANK");
    // Same as above, but for amd/intel
    unsetenv("vblank_mode");
#endif

    signal(SIGINT, sigint_handler);
    signal(SIGTERM, sigint_handler);
#ifndef _WIN32
    signal(SIGUSR1, signal_ignore);
    signal(SIGUSR2, signal_ignore);
    signal(SIGRTMIN, signal_ignore);
    signal(SIGRTMIN+1, signal_ignore);
    signal(SIGRTMIN+2, signal_ignore);
    signal(SIGRTMIN+3, signal_ignore);
    signal(SIGRTMIN+4, signal_ignore);
    signal(SIGRTMIN+5, signal_ignore);
    signal(SIGRTMIN+6, signal_ignore);
#endif

    gsr::GsrInfo gsr_info;
    // TODO: Show the error in ui
    gsr::GsrInfoExitStatus gsr_info_exit_status = gsr::get_gpu_screen_recorder_info(&gsr_info);
    if(gsr_info_exit_status != gsr::GsrInfoExitStatus::OK) {
        fprintf(stderr, "Error: failed to get sgsr info, error: %d\n", (int)gsr_info_exit_status);
        exit(1);
    }

    gsr::SupportedCaptureOptions capture_options = gsr::get_supported_capture_options(gsr_info);

    gsr::egl_functions egl_funcs;
#ifndef _WIN32
    mgl_context *context = mgl_get_context();
    egl_funcs.eglGetError = (decltype(egl_funcs.eglGetError))context->gl.eglGetProcAddress("eglGetError");
    egl_funcs.eglCreateImage = (decltype(egl_funcs.eglCreateImage))context->gl.eglGetProcAddress("eglCreateImage");
    egl_funcs.eglDestroyImage = (decltype(egl_funcs.eglDestroyImage))context->gl.eglGetProcAddress("eglDestroyImage");
    egl_funcs.glEGLImageTargetTexture2DOES = (decltype(egl_funcs.glEGLImageTargetTexture2DOES))context->gl.eglGetProcAddress("glEGLImageTargetTexture2DOES");
    egl_funcs.eglQueryDisplayAttribEXT = (decltype(egl_funcs.eglQueryDisplayAttribEXT))context->gl.eglGetProcAddress("eglQueryDisplayAttribEXT");
    egl_funcs.eglQueryDeviceStringEXT = (decltype(egl_funcs.eglQueryDeviceStringEXT))context->gl.eglGetProcAddress("eglQueryDeviceStringEXT");

    if(!egl_funcs.eglGetError || !egl_funcs.eglCreateImage || !egl_funcs.eglDestroyImage || !egl_funcs.glEGLImageTargetTexture2DOES) {
        fprintf(stderr, "Error: required opengl functions not available on your system\n");
        exit(1);
    }
#endif

    fprintf(stderr, "Info: gsr ui is now ready, waiting for inputs. Press %s to show/hide the overlay\n", show_hide_hotkey_str.c_str());

    auto overlay = std::make_unique<gsr::Overlay>(resources_path, std::move(gsr_info), std::move(capture_options), egl_funcs, wayland_dpy);
    if(launch_action == LaunchAction::LAUNCH_SHOW)
        overlay->show();
    else if(launch_action == LaunchAction::LAUNCH_HIDE_ANNOUNCE) {
        const std::string msg = TRF("Press %s to open the GPU Screen Recorder UI", show_hide_hotkey_str.c_str());
        overlay->show_notification(msg.c_str(), 5.0, mgl::Color(255, 255, 255), gsr::get_color_theme().tint_color, gsr::NotificationType::NOTICE, nullptr, gsr::NotificationLevel::ERROR);
    }

    rpc_add_commands(rpc.get(), overlay.get());

    tray->on_toggle_show = [&overlay]() { overlay->toggle_show(); };
    tray->on_toggle_record = [&overlay]() { overlay->toggle_record(gsr::RecordForceType::NONE); };
    tray->on_toggle_replay = [&overlay]() { overlay->toggle_replay(); };
    tray->on_save_replay = [&overlay]() { overlay->save_replay(); };
    tray->on_quit = [&overlay]() {
        overlay->stop_record();
        overlay->stop_replay();
        overlay->stop_stream();
        overlay->exit("exit");
    };

    // Evacuating from lennart's botnet to XDG (a.k.a. 'the spec that nobody actually follows').
    // TODO: Remove all this garbage related to systemd in 1-2 months and remove the systemd service file as well.
    // This garbage shit is needed because the systemd user daemon isn't always available at xdg autostart o algo
    const bool systemd_service_ready = gsr::wait_until_systemd_user_service_available();
    constexpr const char *deprecated_systemd_service_name = "sourisgsr.service";
    if(systemd_service_ready && gsr::is_systemd_service_enabled(deprecated_systemd_service_name)) {
        const int autostart_result = gsr::set_xdg_autostart(true);
        if(autostart_result == 67) {
            const bool is_flatpak = getenv("FLATPAK_ID") != nullptr;
            const char *startup_command = is_flatpak ? "flatpak run com.sourisgsr.recorder sgsr-ui" : "sgsr-ui launch-daemon";
            overlay->show_notification(
                TRF("GPU Screen Recorder UI autostart via systemd is deprecated. To migrate: install and configure 'dex' (recommended), or manually add '%s' to your desktop autostart entries.", startup_command).c_str(),
                10.0, mgl::Color(255, 255, 255), mgl::Color(255, 0, 0),
                gsr::NotificationType::NOTICE, nullptr, gsr::NotificationLevel::ERROR);
        } else {
            gsr::disable_systemd_service(deprecated_systemd_service_name);
            gsr::remove_flatpak_systemd_service_file(deprecated_systemd_service_name);
            overlay->show_notification(
                TR("GPU Screen Recorder UI startup has been switched from systemd service to XDG autostart."),
                8.0, mgl::Color(255, 255, 255), gsr::get_color_theme().tint_color,
                gsr::NotificationType::NOTICE, nullptr, gsr::NotificationLevel::INFO);
        }
    }

    gsr::replace_xdg_autostart_with_current_gsr_type();

    // TODO: Add hotkeys in Overlay when using x11 global hotkeys. The hotkeys in Overlay should duplicate each key that is used for x11 global hotkeys.

    std::string exit_reason;
    mgl::Clock timer;
    double frame_prev_time = 0.0;

    while(running && mgl_is_connected_to_display_server() && !overlay->should_exit(exit_reason)) {
        const double frame_start_time_seconds = timer.get_elapsed_time_seconds();
        const double frame_delta_seconds = frame_start_time_seconds - frame_prev_time;
        frame_prev_time = frame_start_time_seconds;
        gsr::set_frame_delta_seconds(frame_delta_seconds);
        gsr::set_frame_start_time_seconds(frame_start_time_seconds);

        rpc->poll();
        tray->set_icon(get_tray_icon(overlay.get()));
        tray->set_enabled(overlay->get_config().main_config.show_tray_icon);
        tray->poll();
        overlay->handle_events();
        if(!overlay->draw()) {
            usleep(overlay->is_notification_visible() ? (16 * 1000) : (100 * 1000));
            mgl_ping_display_server();
        }
    }

    const bool connected_to_display_server = mgl_is_connected_to_display_server();

    fprintf(stderr, "Info: shutting down!\n");
    rpc.reset();
    tray.reset();
    overlay.reset();
    mgl_deinit();
#ifndef _WIN32
    /* Disconnect the borrowed Wayland display only after mgl_deinit and the
       overlay destructor - both may use the connection during teardown. */
    if(wayland_dpy)
        wl_display_disconnect(wayland_dpy);
#endif

    if(exit_reason == "exit") {
        return 0;
    }

    if(killed)
        return 0;

    if(connected_to_display_server)
        return 1;

    return 0;
}

#ifdef _WIN32
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    return main(__argc, __argv);
}
#endif
