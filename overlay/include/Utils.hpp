#pragma once

#include <functional>
#include <string_view>
#include <map>
#include <string>
#include <stdint.h>

namespace gsr {
    struct KeyValue {
        std::string_view key;
        std::string_view value;
    };

    using StringSplitCallback = std::function<bool(std::string_view line)>;

    void string_split_char(std::string_view str, char delimiter, StringSplitCallback callback_func);
    bool starts_with(std::string_view str, const char *substr);
    bool starts_with(std::string_view str, std::string_view substr);
    bool ends_with(std::string_view str, const char *substr);
    std::string strip(const std::string &str);
    std::string truncate_utf8(const std::string &str, size_t max_characters);

    std::string get_home_dir();
    std::string get_config_dir();
    std::string get_state_dir();
    std::string get_cache_dir();
    void remove_portal_restore_token();

    // Runtime installation paths (the directory next to sgsr-ui.exe on Windows).
    void set_runtime_paths(const std::string &resources_path, const std::string &tools_path);
    const std::string& get_runtime_resources_path();
    const std::string& get_runtime_tools_path();
    std::string get_executable_directory();

    // Whoever designed xdg-user-dirs is retarded. Why are some XDG variables environment variables
    // while others are in this pseudo shell config file ~/.config/user-dirs.dirs
    std::map<std::string, std::string> get_xdg_variables();

    std::string get_videos_dir();
    std::string get_pictures_dir();

    // Returns 0 on success
    int create_directory_recursive(char *path);
    bool file_get_content(const char *filepath, std::string &file_content);
    bool file_overwrite(const char *filepath, const std::string &data);
    bool file_rename(const char *old_filepath, const char *new_filepath);
    bool file_remove(const char *filepath);
    int64_t get_regular_file_size(const char *filepath);

    // Returns the path to the parent directory (ignoring trailing /)
    // of "." if there is no parent directory and the directory path is relative
    std::string get_parent_directory(std::string_view directory);
    std::string filepath_get_filename(const char *filepath);
    std::string filepath_get_directory(const char *filepath);
    std::string filepath_get_file_extension(std::string_view filepath);
    std::string get_date_str(bool with_spaces);
    std::string format_duration(double duration_seconds);
    std::string format_minutes_seconds(double duration_seconds);
    std::string format_decimal_number(double value, int max_decimals);
    double bytes_to_mebibytes(double bytes);
    std::string format_mebibytes(double mebibytes, int max_decimals);
    bool open_directory_in_file_manager(const std::string &directory);

    // XDG Autostart helpers — toggle ~/.config/autostart/sgsr-ui.desktop
    bool is_xdg_autostart_enabled();
    // Returns 0 on success
    int set_xdg_autostart(bool enable);
    void replace_xdg_autostart_with_current_gsr_type();

    // Systemd user service helpers
    bool wait_until_systemd_user_service_available();
    bool is_systemd_service_enabled(const char *service_name);
    bool disable_systemd_service(const char *service_name);
    void remove_flatpak_systemd_service_file(const char *service_name);

    // True when the current session is a Wayland session (unconditionally true on Linux Wayland).
    bool is_wayland_layer_shell_overlay_session();
}