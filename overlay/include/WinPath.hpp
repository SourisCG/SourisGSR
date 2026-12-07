#pragma once

/*
    Windows path helpers shared by the overlay UI.

    The functions in this header are intentionally small and dependency free so
    they can be unit tested without pulling in the GUI. Paths are UTF-8 strings
    (as used everywhere else in the overlay); conversion to/from UTF-16 happens
    only at the Win32 boundary.

    Linux keeps its existing POSIX behaviour; callers guard the Windows code
    paths with #ifdef _WIN32.
*/

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <ctime>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include "Win32Compat.hpp"
#include <filesystem>
#endif

namespace gsr {
namespace winpath {

#ifdef _WIN32
    inline constexpr char preferred_separator = '\\';
#else
    inline constexpr char preferred_separator = '/';
#endif

    inline bool is_separator(char c) {
        return c == '/' || c == '\\';
    }

    inline bool is_virtual_directory(std::string_view path) {
        return path.empty() || path == "Drives" || path == "This PC" || path == "PC";
    }

    inline bool is_unc_path(std::string_view path) {
        return path.size() >= 2 && is_separator(path[0]) && is_separator(path[1]);
    }

    inline bool is_drive_prefix(std::string_view path) {
        return path.size() >= 2 && std::isalpha((unsigned char)path[0]) && path[1] == ':';
    }

    inline bool is_drive_root(std::string_view path) {
        if(path.size() == 2 && is_drive_prefix(path))
            return true;
        return path.size() == 3 && is_drive_prefix(path) && is_separator(path[2]);
    }

    inline bool is_absolute(std::string_view path) {
        if(path.empty())
            return false;
        if(is_separator(path[0]))
            return true;
        return is_drive_prefix(path) && path.size() >= 3 && is_separator(path[2]);
    }

    /* Collapse mixed/trailing separators, "." and "..". Drive roots and UNC
       share roots keep their trailing separator so they remain distinguishable
       from a regular file/directory name. */
    inline std::string normalize(std::string_view path) {
        std::string result(path);
        if(result.empty() || is_virtual_directory(result))
            return result;

        for(char &c : result) {
            if(is_separator(c))
                c = preferred_separator;
        }

        // "C:" has no directory component; treat it as the drive root.
        if(result.size() == 2 && is_drive_prefix(result))
            return result + preferred_separator;

        std::string prefix;
        bool absolute = false;
        size_t pos = 0;
        const size_t npos = std::string::npos;

        if(is_unc_path(result)) {
            const size_t server_start = 2;
            const size_t server_end = result.find(preferred_separator, server_start);
            if(server_end == npos)
                return result;
            const size_t share_start = server_end + 1;
            const size_t share_end = result.find(preferred_separator, share_start);
            if(share_end == npos) {
                if(result.back() != preferred_separator)
                    result += preferred_separator;
                return result;
            }
            prefix = result.substr(0, share_end + 1);
            pos = share_end + 1;
            absolute = true;
        } else if(is_drive_prefix(result)) {
            prefix = result.substr(0, 2);
            if(result.size() >= 3 && is_separator(result[2])) {
                prefix += preferred_separator;
                pos = 3;
                absolute = true;
            } else {
                pos = 2;
            }
        } else if(is_separator(result[0])) {
            prefix = std::string(1, preferred_separator);
            pos = 1;
            absolute = true;
        }

        std::vector<std::string> components;
        while(pos <= result.size()) {
            size_t next = result.find(preferred_separator, pos);
            const bool last = next == npos;
            if(last)
                next = result.size();

            std::string component = result.substr(pos, next - pos);
            if(component == ".") {
                // skip
            } else if(component == "..") {
                if(!components.empty() && components.back() != "..")
                    components.pop_back();
                else if(!absolute)
                    components.push_back(std::move(component));
            } else if(!component.empty()) {
                components.push_back(std::move(component));
            }

            if(last)
                break;
            pos = next + 1;
        }

        std::string out = prefix;
        const bool prefix_has_separator = !out.empty() && out.back() == preferred_separator;
        for(size_t i = 0; i < components.size(); ++i) {
            if(i != 0 || (absolute && !prefix_has_separator))
                out += preferred_separator;
            out += components[i];
        }

        if(out.empty()) {
            if(absolute)
                out = prefix;
            else
                out = ".";
        }
        return out;
    }

    inline std::string root(std::string_view path) {
        const std::string normalized = normalize(path);
        if(normalized.empty() || is_virtual_directory(normalized))
            return std::string();

        if(is_unc_path(normalized)) {
            const size_t server_end = normalized.find(preferred_separator, 2);
            if(server_end == std::string::npos)
                return normalized;
            const size_t share_end = normalized.find(preferred_separator, server_end + 1);
            if(share_end == std::string::npos)
                return normalized;
            return normalized.substr(0, share_end + 1);
        }

        if(is_drive_prefix(normalized)) {
            // "C:foo" is drive-relative; its root is "C:", not "C:\".
            if(normalized.size() >= 3 && is_separator(normalized[2]))
                return normalized.substr(0, 3);
            return normalized.substr(0, 2);
        }

        if(is_separator(normalized[0]))
            return std::string(1, normalized[0]);

        return std::string();
    }

    inline std::string parent(std::string_view path) {
        const std::string normalized = normalize(path);
        if(normalized.empty())
            return std::string();
        if(is_virtual_directory(normalized))
            return std::string();
        if(normalized == ".")
            return ".";

        const std::string path_root = root(normalized);
        if(!path_root.empty() && normalized == path_root)
            return std::string();

        if(path_root.empty()) {
            const size_t separator = normalized.find_last_of("\\/");
            if(separator == std::string::npos)
                return ".";
            if(separator == 0)
                return std::string(1, normalized[0]);
            return normalize(normalized.substr(0, separator));
        }

        const size_t separator = normalized.find_last_of("\\/");
        if(separator == std::string::npos || separator + 1 <= path_root.size())
            return path_root;
        return normalize(normalized.substr(0, separator));
    }

    inline std::string join(std::string_view base, std::string_view child) {
        if(child.empty())
            return normalize(base);
        if(is_virtual_directory(base))
            return normalize(child);
        if(is_absolute(child) || is_unc_path(child))
            return normalize(child);

        std::string result = normalize(base);
        if(is_virtual_directory(result))
            return normalize(child);

        size_t first = 0;
        while(first < child.size() && is_separator(child[first]))
            ++first;
        const std::string_view trimmed_child = child.substr(first);

        if(trimmed_child.empty())
            return result;
        if(result.empty() || is_virtual_directory(result))
            return normalize(trimmed_child);

        if(result.back() != preferred_separator)
            result += preferred_separator;
        result.append(trimmed_child.data(), trimmed_child.size());
        return normalize(result);
    }

#ifdef _WIN32
    inline std::wstring utf8_to_wide(std::string_view str) {
        if(str.empty())
            return std::wstring();

        const int length = (int)str.size();
        int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, str.data(), length, nullptr, 0);
        if(count <= 0)
            count = MultiByteToWideChar(CP_UTF8, 0, str.data(), length, nullptr, 0);
        if(count <= 0)
            return std::wstring();

        std::wstring result((size_t)count, L'\0');
        const int written = MultiByteToWideChar(CP_UTF8, 0, str.data(), length, result.data(), count);
        if(written <= 0)
            return std::wstring();
        result.resize((size_t)written);
        return result;
    }

    inline std::string wide_to_utf8(std::wstring_view str) {
        if(str.empty())
            return std::string();

        const int length = (int)str.size();
        int count = WideCharToMultiByte(CP_UTF8, 0, str.data(), length, nullptr, 0, nullptr, nullptr);
        if(count <= 0)
            return std::string();

        std::string result((size_t)count, '\0');
        const int written = WideCharToMultiByte(CP_UTF8, 0, str.data(), length, result.data(), count, nullptr, nullptr);
        if(written <= 0)
            return std::string();
        result.resize((size_t)written);
        return result;
    }
#endif

    inline int compare_ignore_case(std::string_view a, std::string_view b) {
        if(a.empty() && b.empty())
            return 0;
        if(a.empty())
            return -1;
        if(b.empty())
            return 1;
#ifdef _WIN32
        const std::wstring wide_a = utf8_to_wide(a);
        const std::wstring wide_b = utf8_to_wide(b);
        const int result = CompareStringOrdinal(wide_a.data(), (int)wide_a.size(), wide_b.data(), (int)wide_b.size(), TRUE);
        if(result == CSTR_LESS_THAN)
            return -1;
        if(result == CSTR_GREATER_THAN)
            return 1;
        if(result == CSTR_EQUAL)
            return 0;
#endif
        const size_t common = std::min(a.size(), b.size());
        for(size_t i = 0; i < common; ++i) {
            const unsigned char ca = (unsigned char)std::tolower((unsigned char)a[i]);
            const unsigned char cb = (unsigned char)std::tolower((unsigned char)b[i]);
            if(ca != cb)
                return ca < cb ? -1 : 1;
        }
        if(a.size() == b.size())
            return 0;
        return a.size() < b.size() ? -1 : 1;
    }

    inline bool equals_ignore_case(std::string_view a, std::string_view b) {
        return compare_ignore_case(a, b) == 0;
    }

    inline std::string casefold(std::string_view str) {
#ifdef _WIN32
        std::wstring wide = utf8_to_wide(str);
        if(!wide.empty())
            CharLowerBuffW(wide.data(), (DWORD)wide.size());
        return wide_to_utf8(wide);
#else
        std::string result(str);
        for(char &c : result)
            c = (char)std::tolower((unsigned char)c);
        return result;
#endif
    }

#ifdef _WIN32
    enum class ListDirectoryResult {
        Ok,
        VirtualRoot,
        NotFound,
        NotADirectory,
        PermissionDenied,
        Error
    };

    struct DirectoryEntry {
        std::string name;
        std::string full_path;
        std::time_t last_modified_seconds = 0;
    };

    inline std::string list_directory_result_string(ListDirectoryResult result) {
        switch(result) {
            case ListDirectoryResult::Ok: return "ok";
            case ListDirectoryResult::VirtualRoot: return "virtual root";
            case ListDirectoryResult::NotFound: return "directory not found";
            case ListDirectoryResult::NotADirectory: return "path is not a directory";
            case ListDirectoryResult::PermissionDenied: return "permission denied";
            case ListDirectoryResult::Error: return "failed to read directory";
        }
        return "failed to read directory";
    }

    inline ListDirectoryResult classify_error(const std::error_code &ec) {
        if(ec == std::errc::permission_denied || ec == std::errc::operation_not_permitted)
            return ListDirectoryResult::PermissionDenied;
        if(ec == std::errc::no_such_file_or_directory)
            return ListDirectoryResult::NotFound;
        if(ec == std::errc::not_a_directory)
            return ListDirectoryResult::NotADirectory;
        return ListDirectoryResult::Error;
    }

    inline std::time_t file_time_to_time_t(std::filesystem::file_time_type file_time, bool valid) {
        if(!valid)
            return 0;
        using namespace std::chrono;
        const auto system_time = time_point_cast<system_clock::duration>(
            file_time - std::filesystem::file_time_type::clock::now() + system_clock::now());
        return system_clock::to_time_t(system_time);
    }

    /* Lists subdirectories honouring hidden/system attributes (AppData and
       ProgramData must be navigable) while skipping directories the process
       cannot read. Powershell "This PC" is reported separately. */
    inline ListDirectoryResult list_subdirectories(std::string_view directory, std::vector<DirectoryEntry> &entries, std::string &error_message) {
        entries.clear();
        error_message.clear();

        if(is_virtual_directory(directory))
            return ListDirectoryResult::VirtualRoot;

        const std::string normalized = normalize(directory);
        const std::wstring wide_directory = utf8_to_wide(normalized);
        if(wide_directory.empty()) {
            error_message = "Invalid directory path";
            return ListDirectoryResult::Error;
        }

        std::error_code ec;
        const std::filesystem::path fs_directory(wide_directory);
        const std::filesystem::file_status status = std::filesystem::status(fs_directory, ec);
        if(ec) {
            error_message = std::string(list_directory_result_string(classify_error(ec))) + " (" + ec.message() + ")";
            return classify_error(ec);
        }
        if(!std::filesystem::exists(status)) {
            error_message = std::string(list_directory_result_string(ListDirectoryResult::NotFound));
            return ListDirectoryResult::NotFound;
        }
        if(!std::filesystem::is_directory(status)) {
            error_message = std::string(list_directory_result_string(ListDirectoryResult::NotADirectory));
            return ListDirectoryResult::NotADirectory;
        }

        std::filesystem::directory_iterator it(fs_directory, std::filesystem::directory_options::skip_permission_denied, ec);
        if(ec) {
            const ListDirectoryResult result = classify_error(ec);
            error_message = std::string(list_directory_result_string(result)) + " (" + ec.message() + ")";
            return result;
        }

        const std::filesystem::directory_iterator end;
        while(it != end) {
            std::error_code entry_ec;
            const std::filesystem::directory_entry &entry = *it;
            if(entry.is_directory(entry_ec) && !entry_ec) {
                const std::wstring wide_name = entry.path().filename().wstring();
                std::string name = wide_to_utf8(wide_name);
                if(!name.empty() && name != "." && name != "..") {
                    DirectoryEntry directory_entry;
                    directory_entry.name = std::move(name);
                    directory_entry.full_path = wide_to_utf8(entry.path().wstring());
                    std::error_code time_ec;
                    const std::filesystem::file_time_type last_write = entry.last_write_time(time_ec);
                    directory_entry.last_modified_seconds = file_time_to_time_t(last_write, !time_ec);
                    entries.push_back(std::move(directory_entry));
                }
            }

            it.increment(ec);
            if(ec) {
                const ListDirectoryResult result = classify_error(ec);
                error_message = std::string(list_directory_result_string(result)) + " (" + ec.message() + ")";
                entries.clear();
                return result;
            }
        }

        std::sort(entries.begin(), entries.end(), [](const DirectoryEntry &a, const DirectoryEntry &b) {
            const int compare = compare_ignore_case(a.name, b.name);
            if(compare != 0)
                return compare < 0;
            return a.name < b.name;
        });
        return ListDirectoryResult::Ok;
    }
#endif

} // namespace winpath
} // namespace gsr
