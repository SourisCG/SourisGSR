#include "../include/Utils.hpp"
#include "../include/Process.hpp"
#include "../include/Translation.hpp"
#ifdef _WIN32
#include "../include/Win32Compat.hpp"
#include "../include/WinPath.hpp"
#include <shlobj.h>
#include <shlwapi.h>
#include <shellapi.h>
#else
#include <unistd.h>
#include <pwd.h>
#include <sys/wait.h>
#endif
#include <errno.h> // errno
#include <stdlib.h>
#include <stdio.h>
#include <algorithm>
#include <optional>
#include <fcntl.h>
#include <limits.h>
#include <string.h>
#include <sys/stat.h>
#include <filesystem>
#include <time.h>
#ifndef _WIN32
extern "C" {
#include <mgl/system/clock.h>
#include <mgl/system/utf8.h>
}
#endif

namespace gsr {
#ifdef _WIN32
    static std::wstring utf8_to_wide(const std::string &str) {
        if(str.empty())
            return std::wstring();
        const int size = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), (int)str.size(), nullptr, 0);
        if(size <= 0)
            return std::wstring();
        std::wstring result((size_t)size, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, str.c_str(), (int)str.size(), result.data(), size);
        return result;
    }

    static std::string known_folder_path(REFKNOWNFOLDERID folder_id) {
        PWSTR wide_path = nullptr;
        if(FAILED(SHGetKnownFolderPath(folder_id, KF_FLAG_CREATE, nullptr, &wide_path)) || !wide_path)
            return std::string();

        std::string result = winpath::wide_to_utf8(std::wstring_view(wide_path));
        CoTaskMemFree(wide_path);
        return result;
    }

    static std::string get_windows_exe_path() {
        wchar_t buffer[32768]{};
        const DWORD length = GetModuleFileNameW(NULL, buffer, (DWORD)(sizeof(buffer) / sizeof(buffer[0])));
        if(length == 0)
            return std::string();
        const int utf8_size = WideCharToMultiByte(CP_UTF8, 0, buffer, (int)length, nullptr, 0, nullptr, nullptr);
        if(utf8_size <= 0)
            return std::string();
        std::string result((size_t)utf8_size, '\0');
        WideCharToMultiByte(CP_UTF8, 0, buffer, (int)length, result.data(), utf8_size, nullptr, nullptr);
        return result;
    }
#endif

    static std::string g_resources_path;
    static std::string g_tools_path;

    void set_runtime_paths(const std::string &resources_path, const std::string &tools_path) {
        g_resources_path = resources_path;
        g_tools_path = tools_path;
    }

    const std::string& get_runtime_resources_path() {
        return g_resources_path;
    }

    const std::string& get_runtime_tools_path() {
        return g_tools_path;
    }

    std::string get_executable_directory() {
#ifdef _WIN32
        const std::string exe_path = get_windows_exe_path();
        const size_t separator = exe_path.find_last_of("\\/");
        return separator == std::string::npos ? std::string(".") : exe_path.substr(0, separator);
#else
        char buffer[PATH_MAX];
        const ssize_t length = readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
        if(length <= 0)
            return ".";
        buffer[length] = '\0';
        std::string exe_path(buffer);
        const size_t separator = exe_path.find_last_of('/');
        return separator == std::string::npos ? std::string(".") : exe_path.substr(0, separator);
#endif
    }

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

#ifndef _WIN32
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
#endif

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
#ifdef _WIN32
        size_t character_count = 0;
        size_t byte_index = 0;
        while(byte_index < str.size()) {
            const unsigned char c = (unsigned char)str[byte_index];
            size_t codepoint_length = 1;
            if((c & 0x80) == 0)
                codepoint_length = 1;
            else if((c & 0xE0) == 0xC0)
                codepoint_length = 2;
            else if((c & 0xF0) == 0xE0)
                codepoint_length = 3;
            else if((c & 0xF8) == 0xF0)
                codepoint_length = 4;

            if(character_count >= max_characters)
                break;

            ++character_count;
            byte_index += std::min(codepoint_length, str.size() - byte_index);
        }

        if(byte_index >= str.size())
            return str;
        return str.substr(0, byte_index) + "...";
#else
        const unsigned char *data = (const unsigned char*)str.data();
        if(mgl_utf8_get_character_count(data, str.size()) <= max_characters)
            return str;
        return str.substr(0, mgl_utf8_index_to_byte_index(data, str.size(), max_characters)) + "...";
#endif
    }

    std::string get_home_dir() {
#ifdef _WIN32
        std::string home_dir = known_folder_path(FOLDERID_Profile);
        if(home_dir.empty()) {
            const char *user_profile = getenv("USERPROFILE");
            home_dir = user_profile ? user_profile : "C:\\";
        }
        return home_dir;
#else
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
#endif
    }

    std::string get_config_dir() {
#ifdef _WIN32
        std::string config_dir = known_folder_path(FOLDERID_RoamingAppData);
        if(config_dir.empty())
            config_dir = get_home_dir() + "\\AppData\\Roaming";
        return config_dir + "\\sourisgsr";
#else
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
#endif
    }

    std::string get_state_dir() {
#ifdef _WIN32
        std::string state_home = known_folder_path(FOLDERID_LocalAppData);
        if(state_home.empty())
            state_home = get_home_dir() + "\\AppData\\Local";
        return state_home + "\\sourisgsr\\state";
#else
        const char *xdg_state_home = getenv("XDG_STATE_HOME");
        const std::string state_home = (xdg_state_home && xdg_state_home[0]) ? xdg_state_home : get_home_dir() + "/.local/state";
        return state_home + "/gsr-ui";
#endif
    }

    std::string get_cache_dir() {
#ifdef _WIN32
        std::string cache_home = known_folder_path(FOLDERID_LocalAppData);
        if(cache_home.empty())
            cache_home = get_home_dir() + "\\AppData\\Local";
        return cache_home + "\\sourisgsr\\cache";
#else
        const char *xdg_cache_home = getenv("XDG_CACHE_HOME");
        const std::string cache_home = (xdg_cache_home && xdg_cache_home[0]) ? xdg_cache_home : get_home_dir() + "/.cache";
        return cache_home + "/gsr-ui";
#endif
    }

    void remove_portal_restore_token() {
        const std::string restore_token_filepath = get_config_dir() + "/restore_token";
        file_remove(restore_token_filepath.c_str());
    }

    // Whoever designed xdg-user-dirs is retarded. Why are some XDG variables environment variables
    // while others are in this pseudo shell config file ~/.config/user-dirs.dirs
    std::map<std::string, std::string> get_xdg_variables() {
#ifdef _WIN32
        return {};
#else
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
#endif
    }

    std::string get_videos_dir() {
#ifdef _WIN32
        std::string base_dir = known_folder_path(FOLDERID_Videos);
        if(base_dir.empty())
            base_dir = get_home_dir() + "\\Videos";
        const std::string videos_dir = winpath::join(base_dir, "SourisGSR");
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(winpath::utf8_to_wide(videos_dir)), ec);
        return videos_dir;
#else
        auto xdg_vars = get_xdg_variables();
        std::string xdg_videos_dir = xdg_vars["XDG_VIDEOS_DIR"];
        if(xdg_videos_dir.empty())
            xdg_videos_dir = get_home_dir() + "/Videos";
        return xdg_videos_dir;
#endif
    }

    std::string get_pictures_dir() {
#ifdef _WIN32
        std::string base_dir = known_folder_path(FOLDERID_Pictures);
        if(base_dir.empty())
            base_dir = get_home_dir() + "\\Pictures";
        const std::string pictures_dir = winpath::join(base_dir, "SourisGSR");
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(winpath::utf8_to_wide(pictures_dir)), ec);
        return pictures_dir;
#else
        auto xdg_vars = get_xdg_variables();
        std::string xdg_videos_dir = xdg_vars["XDG_PICTURES_DIR"];
        if(xdg_videos_dir.empty())
            xdg_videos_dir = get_home_dir() + "/Pictures";
        return xdg_videos_dir;
#endif
    }

    int create_directory_recursive(char *path) {
        if(!path || !path[0])
            return -1;

#ifdef _WIN32
        std::error_code ec;
        const std::wstring wide_path = utf8_to_wide(path);
        if(wide_path.empty())
            return -1;
        const std::filesystem::path fs_path(wide_path);
        std::filesystem::create_directories(fs_path, ec);
        if(ec && !std::filesystem::is_directory(fs_path))
            return -1;
        return 0;
#else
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
#endif
    }

    bool file_get_content(const char *filepath, std::string &file_content) {
        file_content.clear();
        bool success = false;

#ifdef _WIN32
        FILE *file = _wfopen(utf8_to_wide(filepath).c_str(), L"rb");
#else
        FILE *file = fopen(filepath, "rb");
#endif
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

#ifdef _WIN32
        FILE *file = _wfopen(utf8_to_wide(filepath).c_str(), L"wb");
#else
        FILE *file = fopen(filepath, "wb");
#endif
        if(!file)
            return success;

        if(fwrite(data.data(), 1, data.size(), file) == data.size())
            success = true;

        fclose(file);
        return success;
    }

    bool file_rename(const char *old_filepath, const char *new_filepath) {
#ifdef _WIN32
        return MoveFileExW(utf8_to_wide(old_filepath).c_str(), utf8_to_wide(new_filepath).c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
#else
        return rename(old_filepath, new_filepath) == 0;
#endif
    }

    bool file_remove(const char *filepath) {
#ifdef _WIN32
        if(DeleteFileW(utf8_to_wide(filepath).c_str()))
            return true;
        return GetLastError() == ERROR_FILE_NOT_FOUND;
#else
        return unlink(filepath) == 0;
#endif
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
#ifdef _WIN32
        const std::wstring wide_directory = winpath::utf8_to_wide(directory);
        if(wide_directory.empty())
            return false;
        const HINSTANCE result = ShellExecuteW(NULL, L"open", wide_directory.c_str(), NULL, NULL, SW_SHOWNORMAL);
        return (INT_PTR)result > 32;
#else
        const char *args[] = { "xdg-open", directory.c_str(), nullptr };
        return exec_program_on_host_daemonized(args);
#endif
    }

    int64_t get_regular_file_size(const char *filepath) {
#ifdef _WIN32
        struct _stat64 st;
        if(_wstat64(utf8_to_wide(filepath).c_str(), &st) != 0 || !S_ISREG(st.st_mode))
            return -1;
        return (int64_t)st.st_size;
#else
        struct stat st;
        if(stat(filepath, &st) != 0 || !S_ISREG(st.st_mode))
            return -1;
        return (int64_t)st.st_size;
#endif
    }

    static bool is_path_separator(char c) {
        return c == '/' || c == '\\';
    }

    std::string get_parent_directory(std::string_view directory) {
#ifdef _WIN32
        return winpath::parent(directory);
#else
        std::string result;

        while(directory.size() > 1 && is_path_separator(directory.back())) {
            // Keep "C:\" and "/" intact.
            if(directory.size() == 3 && directory[1] == ':')
                break;
            directory.remove_suffix(1);
        }

        size_t prev_slash_index = directory.find_last_of("/\\");
        if(prev_slash_index == std::string_view::npos) {
            result = ".";
        } else if(prev_slash_index == 0) {
            result = "/";
        } else if(prev_slash_index == 2 && directory.size() >= 3 && directory[1] == ':') {
            result = std::string(directory.substr(0, 3));
        } else {
            result = directory.substr(0, prev_slash_index);
        }
        return result;
#endif
    }

    std::string filepath_get_directory(const char *filepath) {
#ifdef _WIN32
        return winpath::parent(filepath);
#else
        std::string result = filepath;
        const size_t last_slash_index = result.find_last_of("/\\");
        if(last_slash_index == std::string::npos)
            result = ".";
        else if(last_slash_index == 2 && result.size() >= 3 && result[1] == ':')
            result = result.substr(0, 3);
        else
            result.erase(last_slash_index);
        return result;
#endif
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
        const size_t last_slash_index = result.find_last_of("/\\");
        if(last_slash_index != std::string::npos)
            result.erase(0, last_slash_index + 1);
        return result;
    }

    bool is_xdg_autostart_enabled() {
#ifdef _WIN32
        HKEY key = NULL;
        if(RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &key) != ERROR_SUCCESS)
            return false;
        wchar_t value[32768]{};
        DWORD value_size = (DWORD)sizeof(value);
        DWORD value_type = 0;
        const LSTATUS status = RegQueryValueExW(key, L"SourisGSR", NULL, &value_type, (LPBYTE)value, &value_size);
        RegCloseKey(key);
        return status == ERROR_SUCCESS && value_type == REG_SZ && value_size > 0;
#else
        const std::optional<std::string> output = get_xdg_autostart_content();
        return output.has_value() && output.value().find("Hidden=true") == std::string::npos;
#endif
    }

    int set_xdg_autostart(bool enable) {
#ifdef _WIN32
        HKEY key = NULL;
        if(RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL) != ERROR_SUCCESS)
            return -1;

        LSTATUS status = ERROR_SUCCESS;
        if(enable) {
            std::string exe_path = get_windows_exe_path();
            const size_t separator = exe_path.find_last_of("\\/");
            if(separator != std::string::npos)
                exe_path = exe_path.substr(0, separator + 1) + "sgsr-ui.exe";
            const int wide_size = MultiByteToWideChar(CP_UTF8, 0, ("\"" + exe_path + "\" launch-daemon").c_str(), -1, nullptr, 0);
            std::wstring command((size_t)wide_size, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, ("\"" + exe_path + "\" launch-daemon").c_str(), -1, command.data(), wide_size);
            status = RegSetValueExW(key, L"SourisGSR", 0, REG_SZ, (const BYTE*)command.c_str(), (DWORD)((command.size() + 1) * sizeof(wchar_t)));
        } else {
            status = RegDeleteValueW(key, L"SourisGSR");
            if(status == ERROR_FILE_NOT_FOUND)
                status = ERROR_SUCCESS;
        }
        RegCloseKey(key);
        return status == ERROR_SUCCESS ? 0 : -1;
#else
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
#endif
    }

    void replace_xdg_autostart_with_current_gsr_type() {
#ifndef _WIN32
        const std::optional<std::string> output = get_xdg_autostart_content();
        if(!output.has_value())
            return;

        const bool is_flatpak = getenv("FLATPAK_ID") != nullptr;
        const bool is_exec_flatpak = output.value().find("flatpak run") != std::string::npos;
        if(is_flatpak != is_exec_flatpak) {
            const bool is_autostart_enabled = output.value().find("Hidden=true") == std::string::npos;
            set_xdg_autostart(is_autostart_enabled);
        }
#endif
    }

    bool wait_until_systemd_user_service_available() {
#ifdef _WIN32
        return false;
#else
        const char *args[] = { "systemctl", "--user", "-q", "is-enabled", "sourisgsr.service", nullptr };
        const char *flatpak_args[] = { "flatpak-spawn", "--host", "--", "systemctl", "--user", "-q", "is-enabled", "sourisgsr.service", nullptr };
        const bool is_flatpak = getenv("FLATPAK_ID") != nullptr;
        return run_command_timeout(is_flatpak ? flatpak_args : args, 1.0, 5.0) >= 0;
#endif
    }

    bool is_systemd_service_enabled(const char *service_name) {
#ifdef _WIN32
        (void)service_name;
        return false;
#else
        const char *args[] = { "systemctl", "--user", "is-enabled", service_name, nullptr };
        std::string output;
        return exec_program_on_host_get_stdout(args, output, false) == 0;
#endif
    }

    bool disable_systemd_service(const char *service_name) {
#ifdef _WIN32
        (void)service_name;
        return false;
#else
        const char *args[] = { "systemctl", "--user", "disable", service_name, nullptr };
        std::string output;
        return exec_program_on_host_get_stdout(args, output, false) == 0;
#endif
    }

    void remove_flatpak_systemd_service_file(const char *service_name) {
#ifndef _WIN32
        const std::string shell_cmd =
            "p=\"${XDG_DATA_HOME:-$HOME/.local/share}/systemd/user/" + std::string(service_name) + "\" && "
            "grep -q 'com.dec05eba.gpu_screen_recorder' \"$p\" && "
            "rm -f \"$p\" && "
            "systemctl --user daemon-reload";

        const char *args[] = { "/bin/sh", "-c", shell_cmd.c_str(), nullptr };
        std::string dummy;
        exec_program_on_host_get_stdout(args, dummy, false);
#else
        (void)service_name;
#endif
    }

    bool is_wayland_layer_shell_overlay_session() {
#ifdef _WIN32
        return false;
#else
        const char *wayland_display = getenv("WAYLAND_DISPLAY");
        return wayland_display && wayland_display[0];
#endif
    }
}
