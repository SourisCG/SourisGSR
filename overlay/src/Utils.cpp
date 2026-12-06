#include "../include/Utils.hpp"
#include "../include/Process.hpp"
#include "../include/Translation.hpp"
#include <errno.h> // errno
#include <stdlib.h>
#include <stdio.h>
#include <algorithm>
#include <optional>
#include <unistd.h>
#include <fcntl.h>
#include <pwd.h>
#include <limits.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <filesystem>
#include <time.h>
extern "C" {
#include <mgl/system/clock.h>
#include <mgl/system/utf8.h>
}

namespace gsr {
    static std::optional<std::string> get_xdg_autostart_content() {
        const char *args[] = {
            "/bin/sh", "-c",
            "cat \"${XDG_CONFIG_HOME:-$HOME/.config}/autostart/sgsr-ui.desktop\"",
            nullptr
        };
        std::string output;
        if(exec_program_on_host_get_stdout(args, output, false) != 0)
            return std::nullopt;
        return output;
    }

    // Returns the exit status or -1 on timeout
    static int run_command_timeout(const char **args, double sleep_time_sec, double timeout_sec) {
        mgl_clock clock;
        mgl_clock_init(&clock);

        do {
            int read_fd = 0;
            const pid_t process_id = exec_program(args, &read_fd, false);
            if(process_id <= 0)
                continue;

            const double time_elapsed_sleep_start = mgl_clock_get_elapsed_time_seconds(&clock);
            pid_t waitpid_result = 0;
            int status = 0;
            do {
                waitpid_result = waitpid(process_id, &status, WNOHANG);
                if(waitpid_result > 0)
                    break;

                usleep(30 * 1000); // 30ms
            } while(mgl_clock_get_elapsed_time_seconds(&clock) - time_elapsed_sleep_start < sleep_time_sec);

            if(waitpid_result > 0) {
                close(read_fd);
                return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
            } else {
                kill(process_id, SIGKILL);
                waitpid(process_id, &status, 0);
                close(read_fd);
            }
        } while(mgl_clock_get_elapsed_time_seconds(&clock) < timeout_sec);

        return -1;
    }

    void string_split_char(std::string_view str, char delimiter, StringSplitCallback callback_func) {
        size_t index = 0;
        while(index < str.size()) {
            size_t new_index = str.find(delimiter, index);
            if(new_index == std::string_view::npos)
                new_index = str.size();

            if(!callback_func(str.substr(index, new_index - index)))
                break;

            index = new_index + 1;
        }
    }

    bool starts_with(std::string_view str, const char *substr) {
        size_t len = strlen(substr);
        return str.size() >= len && memcmp(str.data(), substr, len) == 0;
    }

    bool starts_with(std::string_view str, std::string_view substr) {
        size_t len = substr.size();
        return str.size() >= len && memcmp(str.data(), substr.data(), len) == 0;
    }

    bool ends_with(std::string_view str, const char *substr) {
        size_t len = strlen(substr);
        return str.size() >= len && memcmp(str.data() + str.size() - len, substr, len) == 0;
    }

    std::string strip(const std::string &str) {
        int start_index = 0;
        int str_len = str.size();

        for(int i = 0; i < str_len; ++i) {
            if(str[i] != ' ') {
                start_index += i;
                str_len -= i;
                break;
            }
        }

        for(int i = str_len - 1; i >= 0; --i) {
            if(str[i] != ' ') {
                str_len = i + 1;
                break;
            }
        }

        return str.substr(start_index, str_len);
    }

    std::string truncate_utf8(const std::string &str, size_t max_characters) {
        const unsigned char *data = (const unsigned char*)str.data();
        if(mgl_utf8_get_character_count(data, str.size()) <= max_characters)
            return str;
        return str.substr(0, mgl_utf8_index_to_byte_index(data, str.size(), max_characters)) + "...";
    }

    std::string get_home_dir() {
        const char *home_dir = getenv("HOME");
        if(!home_dir) {
            passwd *pw = getpwuid(getuid());
            home_dir = pw->pw_dir;
        }

        if(!home_dir) {
            fprintf(stderr, "Error: Failed to get home directory of user, using /tmp directory\n");
            home_dir = "/tmp";
        }

        return home_dir;
    }

    std::string get_config_dir() {
        std::string config_dir;
        const char *xdg_config_home = getenv("XDG_CONFIG_HOME");
        if(xdg_config_home) {
            config_dir = xdg_config_home;
        } else {
            config_dir = get_home_dir() + "/.config";
        }
        config_dir += "/sourisgsr";
        static bool migration_checked = false;
        if(!migration_checked) {
            migration_checked = true;
            const std::filesystem::path new_path(config_dir);
            const std::filesystem::path old_path(new_path.parent_path() / "gpu-screen-recorder");
            std::error_code ec;
            if(!std::filesystem::exists(new_path, ec) && std::filesystem::is_directory(old_path, ec)) {
                std::filesystem::copy(old_path, new_path,
                                      std::filesystem::copy_options::recursive, ec);
                if(ec)
                    fprintf(stderr, "Error: failed to migrate configuration from %s to %s: %s\n",
                        old_path.c_str(), new_path.c_str(), ec.message().c_str());
                else
                    fprintf(stderr, "Info: migrated configuration from %s to %s\n",
                        old_path.c_str(), new_path.c_str());
            }
        }
        return config_dir;
    }

    std::string get_state_dir() {
        const char *xdg_state_home = getenv("XDG_STATE_HOME");
        const std::string state_home = (xdg_state_home && xdg_state_home[0]) ? xdg_state_home : get_home_dir() + "/.local/state";
        return state_home + "/gsr-ui";
    }

    std::string get_cache_dir() {
        const char *xdg_cache_home = getenv("XDG_CACHE_HOME");
        const std::string cache_home = (xdg_cache_home && xdg_cache_home[0]) ? xdg_cache_home : get_home_dir() + "/.cache";
        return cache_home + "/gsr-ui";
    }

    void remove_portal_restore_token() {
        const std::string restore_token_filepath = get_config_dir() + "/restore_token";
        unlink(restore_token_filepath.c_str());
    }

    // Whoever designed xdg-user-dirs is retarded. Why are some XDG variables environment variables
    // while others are in this pseudo shell config file ~/.config/user-dirs.dirs
    std::map<std::string, std::string> get_xdg_variables() {
        std::string user_dirs_filepath;
        const char *xdg_config_home = getenv("XDG_CONFIG_HOME");
        if(xdg_config_home) {
            user_dirs_filepath = xdg_config_home;
        } else {
            user_dirs_filepath = get_home_dir() + "/.config";
        }

        user_dirs_filepath += "/user-dirs.dirs";

        std::map<std::string, std::string> result;
        FILE *f = fopen(user_dirs_filepath.c_str(), "rb");
        if(!f)
            return result;

        char line[PATH_MAX];
        while(fgets(line, sizeof(line), f)) {
            int len = strlen(line);
            if(len < 2)
                continue;

            if(line[0] == '#')
                continue;

            if(line[len - 1] == '\n') {
                line[len - 1] = '\0';
                len--;
            }

            if(line[len - 1] != '"')
                continue;

            line[len - 1] = '\0';
            len--;

            const char *sep = strchr(line, '=');
            if(!sep)
                continue;

            if(sep[1] != '\"')
                continue;

            std::string value(sep + 2);
            if(strncmp(value.c_str(), "$HOME/", 6) == 0)
                value = get_home_dir() + value.substr(5);

            std::string key(line, sep - line);
            result[std::move(key)] = std::move(value);
        }

        fclose(f);
        return result;
    }

    std::string get_videos_dir() {
        auto xdg_vars = get_xdg_variables();
        std::string xdg_videos_dir = xdg_vars["XDG_VIDEOS_DIR"];
        if(xdg_videos_dir.empty())
            xdg_videos_dir = get_home_dir() + "/Videos";
        return xdg_videos_dir;
    }

     std::string get_pictures_dir() {
        auto xdg_vars = get_xdg_variables();
        std::string xdg_videos_dir = xdg_vars["XDG_PICTURES_DIR"];
        if(xdg_videos_dir.empty())
            xdg_videos_dir = get_home_dir() + "/Pictures";
        return xdg_videos_dir;
    }

    int create_directory_recursive(char *path) {
        int path_len = strlen(path);
        char *p = path;
        char *end = path + path_len;
        for(;;) {
            char *slash_p = strchr(p, '/');

            // Skips first '/', we don't want to try and create the root directory
            if(slash_p == path) {
                ++p;
                continue;
            }

            if(!slash_p)
                slash_p = end;

            char prev_char = *slash_p;
            *slash_p = '\0';
            int err = mkdir(path, S_IRWXU);
            *slash_p = prev_char;

            if(err == -1 && errno != EEXIST)
                return err;

            if(slash_p == end)
                break;
            else
                p = slash_p + 1;
        }
        return 0;
    }

    bool file_get_content(const char *filepath, std::string &file_content) {
        file_content.clear();
        bool success = false;

        FILE *file = fopen(filepath, "rb");
        if(!file)
            return success;

        fseek(file, 0, SEEK_END);
        long file_size = ftell(file);
        if(file_size != -1) {
            file_content.resize(file_size);
            fseek(file, 0, SEEK_SET);
            if((long)fread(&file_content[0], 1, file_size, file) == file_size)
                success = true;
        }

        fclose(file);
        return success;
    }

    bool file_overwrite(const char *filepath, const std::string &data) {
        bool success = false;

        FILE *file = fopen(filepath, "wb");
        if(!file)
            return success;

        if(fwrite(data.data(), 1, data.size(), file) == data.size())
            success = true;

        fclose(file);
        return success;
    }

    std::string format_duration(double duration_seconds) {
        const long long total_seconds = (long long)duration_seconds;
        char duration[64];
        snprintf(duration, sizeof(duration), "%02lld:%02lld:%02lld", total_seconds / 3600, (total_seconds / 60) % 60, total_seconds % 60);
        return duration;
    }

    std::string format_minutes_seconds(double duration_seconds) {
        const long long total_seconds = std::max(0LL, (long long)duration_seconds);
        char duration[64];
        snprintf(duration, sizeof(duration), "%02lld:%02lld", total_seconds / 60, total_seconds % 60);
        return duration;
    }

    std::string format_decimal_number(double value, int max_decimals) {
        char str[64];
        int length = snprintf(str, sizeof(str), "%.*f", max_decimals, value);
        if(length < 0 || length >= (int)sizeof(str))
            return "";

        if(max_decimals > 0) {
            while(length > 0 && str[length - 1] == '0')
                --length;
            if(length > 0 && str[length - 1] == '.')
                --length;
        }
        return std::string(str, length);
    }

    double bytes_to_mebibytes(double bytes) {
        return bytes / (1024.0 * 1024.0);
    }

    std::string format_mebibytes(double mebibytes, int max_decimals) {
        return TRF("%sMiB", format_decimal_number(mebibytes, max_decimals).c_str());
    }

    bool open_directory_in_file_manager(const std::string &directory) {
        const char *args[] = { "xdg-open", directory.c_str(), nullptr };
        return exec_program_on_host_daemonized(args);
    }

    int64_t get_regular_file_size(const char *filepath) {
        struct stat st;
        if(stat(filepath, &st) != 0 || !S_ISREG(st.st_mode))
            return -1;
        return (int64_t)st.st_size;
    }

    std::string get_parent_directory(std::string_view directory) {
        std::string result;

        while(directory.size() > 1 && directory.back() == '/') {
            directory.remove_suffix(1);
        }

        const size_t prev_slash_index = directory.rfind('/');
        if(prev_slash_index == 0) {
            result = "/";
        } else if(prev_slash_index == std::string_view::npos) {
            result = ".";
        } else {
            result = directory.substr(0, prev_slash_index);
        }
        return result;
    }

    std::string filepath_get_directory(const char *filepath) {
        std::string result = filepath;
        const size_t last_slash_index = result.rfind('/');
        if(last_slash_index == std::string::npos)
            result = ".";
        else
            result.erase(last_slash_index);
        return result;
    }

    std::string filepath_get_file_extension(const std::string_view filepath) {
        std::string result;
        const size_t pos = filepath.rfind(".");
        if(pos != std::string_view::npos)
            result = filepath.substr(pos);
        return result;
    }

    std::string get_date_str(bool with_spaces) {
        char str[128];
        time_t now = time(NULL);
        struct tm *t = localtime(&now);
        if(with_spaces)
            strftime(str, sizeof(str)-1, "%Y-%m-%d %H-%M-%S", t);
        else
            strftime(str, sizeof(str)-1, "%Y-%m-%d_%H-%M-%S", t);
        return str;
    }

    std::string filepath_get_filename(const char *filepath) {
        std::string result = filepath;
        const size_t last_slash_index = result.rfind('/');
        if(last_slash_index != std::string::npos)
            result.erase(0, last_slash_index + 1);
        return result;
    }

    bool is_xdg_autostart_enabled() {
        const std::optional<std::string> output = get_xdg_autostart_content();
        return output.has_value() && output.value().find("Hidden=true") == std::string::npos;
    }

    int set_xdg_autostart(bool enable) {
        const char *xdg_current_desktop = getenv("XDG_CURRENT_DESKTOP");
        if(!xdg_current_desktop || strlen(xdg_current_desktop) == 0) {
            std::string output;
            const char *check_dex_args[] = { "/bin/sh", "-c", "command -v dex", nullptr };
            if(exec_program_on_host_get_stdout(check_dex_args, output, true) != 0)
                return 67;
        }

        const bool is_flatpak = getenv("FLATPAK_ID") != nullptr;
        const char *exec_line = is_flatpak
            ? "Exec=flatpak run com.sourisgsr.recorder sgsr-ui"
            : "Exec=sgsr-ui launch-daemon";

        std::string content =
            "[Desktop Entry]\n"
            "Type=Application\n"
            "Name=GPU Screen Recorder\n"
            "GenericName=Screen recorder\n"
            "Comment=A ShadowPlay-like screen recorder for Linux\n"
            "Icon=sgsr\n" +
            std::string(exec_line) + "\n" +
            "Terminal=false\n" +
            "Hidden=" + (enable ? "false" : "true") + "\n";

        std::string shell_cmd =
            "p=\"${XDG_CONFIG_HOME:-$HOME/.config}/autostart/sgsr-ui.desktop\" && "
            "mkdir -p \"$(dirname \"$p\")\" && "
            "printf '" + content + "' > \"$p\"";

        const char *args[] = { "/bin/sh", "-c", shell_cmd.c_str(), nullptr };
        std::string dummy;
        return exec_program_on_host_get_stdout(args, dummy, true);
    }

    void replace_xdg_autostart_with_current_gsr_type() {
        const std::optional<std::string> output = get_xdg_autostart_content();
        if(!output.has_value())
            return;

        const bool is_flatpak = getenv("FLATPAK_ID") != nullptr;
        const bool is_exec_flatpak = output.value().find("flatpak run") != std::string::npos;
        if(is_flatpak != is_exec_flatpak) {
            const bool is_autostart_enabled = output.value().find("Hidden=true") == std::string::npos;
            set_xdg_autostart(is_autostart_enabled);
        }
    }

    bool wait_until_systemd_user_service_available() {
        const char *args[] = { "systemctl", "--user", "-q", "is-enabled", "sourisgsr.service", nullptr };
        const char *flatpak_args[] = { "flatpak-spawn", "--host", "--", "systemctl", "--user", "-q", "is-enabled", "sourisgsr.service", nullptr };
        const bool is_flatpak = getenv("FLATPAK_ID") != nullptr;
        return run_command_timeout(is_flatpak ? flatpak_args : args, 1.0, 5.0) >= 0;
    }

    bool is_systemd_service_enabled(const char *service_name) {
        const char *args[] = { "systemctl", "--user", "is-enabled", service_name, nullptr };
        std::string output;
        return exec_program_on_host_get_stdout(args, output, false) == 0;
    }

    bool disable_systemd_service(const char *service_name) {
        const char *args[] = { "systemctl", "--user", "disable", service_name, nullptr };
        std::string output;
        return exec_program_on_host_get_stdout(args, output, false) == 0;
    }

    void remove_flatpak_systemd_service_file(const char *service_name) {
        const std::string shell_cmd =
            "p=\"${XDG_DATA_HOME:-$HOME/.local/share}/systemd/user/" + std::string(service_name) + "\" && "
            "grep -q 'com.dec05eba.gpu_screen_recorder' \"$p\" && "
            "rm -f \"$p\" && "
            "systemctl --user daemon-reload";

        const char *args[] = { "/bin/sh", "-c", shell_cmd.c_str(), nullptr };
        std::string dummy;
        exec_program_on_host_get_stdout(args, dummy, false);
    }

    bool is_wayland_layer_shell_overlay_session() {
        const char *wayland_display = getenv("WAYLAND_DISPLAY");
        return wayland_display && wayland_display[0];
    }
}
