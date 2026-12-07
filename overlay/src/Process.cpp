#ifdef _WIN32

#include "../include/Process.hpp"
#include "../include/Utils.hpp"
#include "../include/Win32Compat.hpp"
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <fcntl.h>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace gsr {
    namespace {
        struct ProcessEntry {
            HANDLE handle = NULL;
            DWORD pid = 0;
        };

        std::mutex process_mutex;
        std::unordered_map<pid_t, ProcessEntry> process_handles;
        std::atomic<unsigned int> pipe_counter{0};

        std::wstring utf8_to_wide(const std::string &str) {
            if(str.empty())
                return std::wstring();
            const int size = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), (int)str.size(), nullptr, 0);
            if(size <= 0)
                return std::wstring();
            std::wstring result((size_t)size, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, str.c_str(), (int)str.size(), result.data(), size);
            return result;
        }

        std::string wide_to_utf8(const std::wstring &str) {
            if(str.empty())
                return std::string();
            const int size = WideCharToMultiByte(CP_UTF8, 0, str.c_str(), (int)str.size(), nullptr, 0, nullptr, nullptr);
            if(size <= 0)
                return std::string();
            std::string result((size_t)size, '\0');
            WideCharToMultiByte(CP_UTF8, 0, str.c_str(), (int)str.size(), result.data(), size, nullptr, nullptr);
            return result;
        }

        void debug_print_args(const char **args) {
            fprintf(stderr, "sgsr-ui info: running command:");
            while(*args) {
                fprintf(stderr, " %s", *args);
                ++args;
            }
            fprintf(stderr, "\n");
        }

        bool file_exists(const std::wstring &path) {
            const DWORD attributes = GetFileAttributesW(path.c_str());
            return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
        }

        std::wstring get_executable_directory() {
            wchar_t exe_path[MAX_PATH * 4]{};
            const DWORD length = GetModuleFileNameW(NULL, exe_path, (DWORD)(sizeof(exe_path) / sizeof(exe_path[0])));
            if(length == 0)
                return L".";
            std::wstring path(exe_path, length);
            const size_t last_separator = path.find_last_of(L"\\/");
            return last_separator == std::wstring::npos ? L"." : path.substr(0, last_separator);
        }

        std::wstring resolve_program_path(const std::string &program) {
            std::wstring wide_program = utf8_to_wide(program);
            if(wide_program.empty())
                return wide_program;

            const bool has_separator = wide_program.find_first_of(L"\\/") != std::wstring::npos;
            if(has_separator) {
                if(file_exists(wide_program))
                    return wide_program;
                if(wide_program.find(L'.') == std::wstring::npos && file_exists(wide_program + L".exe"))
                    return wide_program + L".exe";
                return wide_program;
            }

            // Prefer an executable that lives next to sgsr-ui.exe.
            const std::wstring exe_dir = get_executable_directory();
            const std::wstring candidates[] = {
                exe_dir + L"\\" + wide_program + L".exe",
                exe_dir + L"\\" + wide_program,
            };
            for(const std::wstring &candidate : candidates) {
                if(file_exists(candidate))
                    return candidate;
            }

            wchar_t found_path[MAX_PATH * 4]{};
            const wchar_t *search_name = wide_program.c_str();
            std::wstring with_exe;
            if(wide_program.find(L'.') == std::wstring::npos) {
                with_exe = wide_program + L".exe";
                search_name = with_exe.c_str();
            }
            const DWORD found = SearchPathW(NULL, search_name, NULL, (DWORD)(sizeof(found_path) / sizeof(found_path[0])), found_path, NULL);
            if(found > 0)
                return std::wstring(found_path, found);

            return wide_program;
        }

        std::wstring quote_argument(const std::wstring &argument) {
            if(!argument.empty() && argument.find_first_of(L" \t\n\v\"") == std::wstring::npos)
                return argument;

            std::wstring result;
            result.push_back(L'"');
            size_t backslashes = 0;
            for(wchar_t c : argument) {
                if(c == L'\\') {
                    ++backslashes;
                } else if(c == L'"') {
                    result.append(backslashes * 2 + 1, L'\\');
                    result.push_back(L'"');
                    backslashes = 0;
                } else {
                    result.append(backslashes, L'\\');
                    backslashes = 0;
                    result.push_back(c);
                }
            }
            result.append(backslashes * 2, L'\\');
            result.push_back(L'"');
            return result;
        }

        std::wstring build_command_line(const char **args) {
            std::wstring command_line;
            bool first = true;
            while(*args) {
                if(!first)
                    command_line.push_back(L' ');
                first = false;

                std::wstring argument = utf8_to_wide(*args);
                if(command_line.empty())
                    argument = resolve_program_path(*args);
                command_line += quote_argument(argument);
                ++args;
            }
            return command_line;
        }

        HANDLE create_nul_handle(DWORD access) {
            SECURITY_ATTRIBUTES security{};
            security.nLength = sizeof(security);
            security.bInheritHandle = TRUE;
            return CreateFileW(L"NUL", access, FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING, 0, NULL);
        }

        std::wstring make_stdout_filepath(DWORD pid) {
            wchar_t temp_dir[MAX_PATH * 4]{};
            DWORD length = GetTempPathW((DWORD)(sizeof(temp_dir) / sizeof(temp_dir[0])), temp_dir);
            std::wstring directory = length > 0 ? std::wstring(temp_dir, length) : std::wstring(L".");
            if(!directory.empty() && (directory.back() == L'\\' || directory.back() == L'/'))
                directory.pop_back();
            return directory + L"\\sgsr-ui-stdout-" + std::to_wstring(pid) + L"-" + std::to_wstring(pipe_counter.fetch_add(1)) + L".tmp";
        }

        ProcessEntry *find_process_entry_locked(pid_t pid) {
            auto it = process_handles.find(pid);
            return it == process_handles.end() ? nullptr : &it->second;
        }

        HANDLE open_process_handle(DWORD pid) {
            return OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        }

        bool wait_process(DWORD pid, DWORD timeout_ms, DWORD *exit_code) {
            HANDLE handle = NULL;
            bool owns_handle = false;
            {
                std::lock_guard<std::mutex> lock(process_mutex);
                ProcessEntry *entry = find_process_entry_locked((pid_t)pid);
                if(entry && entry->handle) {
                    /* Duplicate under the lock: release_process_handle may
                       close the map's handle as soon as we unlock. */
                    if(!DuplicateHandle(GetCurrentProcess(), entry->handle,
                                        GetCurrentProcess(), &handle,
                                        SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION,
                                        FALSE, 0))
                        handle = NULL;
                    owns_handle = handle != NULL;
                }
            }
            if(!handle) {
                handle = open_process_handle(pid);
                owns_handle = true;
            }
            if(!handle)
                return false;

            const DWORD wait_result = WaitForSingleObject(handle, timeout_ms);
            if(wait_result == WAIT_TIMEOUT) {
                if(owns_handle)
                    CloseHandle(handle);
                return false;
            }

            DWORD code = (DWORD)-1;
            if(exit_code)
                GetExitCodeProcess(handle, &code);

            if(owns_handle)
                CloseHandle(handle);

            if(exit_code)
                *exit_code = code;
            return true;
        }

        void release_process_handle(pid_t pid) {
            std::lock_guard<std::mutex> lock(process_mutex);
            auto it = process_handles.find(pid);
            if(it != process_handles.end()) {
                if(it->second.handle)
                    CloseHandle(it->second.handle);
                process_handles.erase(it);
            }
        }

        pid_t spawn_program(const char **args, int *read_fd, bool debug, bool daemonized, int inherited_fd) {
            if(read_fd)
                *read_fd = -1;
            if(args[0] == nullptr)
                return -1;

            if(debug)
                debug_print_args(args);

            std::wstring command_line = build_command_line(args);
            if(command_line.empty())
                return -1;

            std::vector<wchar_t> mutable_command_line(command_line.begin(), command_line.end());
            mutable_command_line.push_back(L'\0');

            STARTUPINFOW startup_info{};
            startup_info.cb = sizeof(startup_info);
            PROCESS_INFORMATION process_info{};

            HANDLE stdout_file = INVALID_HANDLE_VALUE;
            HANDLE nul_input = INVALID_HANDLE_VALUE;
            HANDLE nul_error = INVALID_HANDLE_VALUE;
            std::wstring stdout_filepath;
            BOOL inherit_handles = FALSE;

            if(read_fd || inherited_fd != -1)
                inherit_handles = TRUE;

            if(inherited_fd != -1) {
                const intptr_t os_handle = _get_osfhandle(inherited_fd);
                if(os_handle != -1)
                    SetHandleInformation((HANDLE)os_handle, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
            }

            if(read_fd) {
                // Windows anonymous pipes cannot be read without blocking, and
                // the UI polls the recorder output. Use a temporary file as the
                // child's stdout; regular file reads never block and return EOF.
                stdout_filepath = make_stdout_filepath(GetCurrentProcessId());
                SECURITY_ATTRIBUTES security{};
                security.nLength = sizeof(security);
                security.bInheritHandle = TRUE;
                stdout_file = CreateFileW(stdout_filepath.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    &security, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
                if(stdout_file == INVALID_HANDLE_VALUE)
                    return -1;
            } else {
                nul_input = create_nul_handle(GENERIC_READ);
                nul_error = create_nul_handle(GENERIC_WRITE);
            }

            if(read_fd) {
                nul_input = create_nul_handle(GENERIC_READ);
                nul_error = create_nul_handle(GENERIC_WRITE);
                startup_info.dwFlags = STARTF_USESTDHANDLES;
                startup_info.hStdInput = nul_input;
                startup_info.hStdOutput = stdout_file;
                startup_info.hStdError = nul_error;
            }

            DWORD creation_flags = CREATE_NO_WINDOW;
            if(daemonized)
                creation_flags |= DETACHED_PROCESS;

            // The child (sgsr.exe with -w portal / the native picker) may need
            // to bring its own dialog to the foreground. Grant it now; the
            // call is best-effort and harmless when the parent already owns
            // the foreground window.
            AllowSetForegroundWindow(ASFW_ANY);

            const BOOL created = CreateProcessW(
                NULL,
                mutable_command_line.data(),
                NULL,
                NULL,
                inherit_handles,
                creation_flags,
                NULL,
                NULL,
                &startup_info,
                &process_info
            );

            if(stdout_file != INVALID_HANDLE_VALUE)
                CloseHandle(stdout_file);
            if(nul_input != INVALID_HANDLE_VALUE)
                CloseHandle(nul_input);
            if(nul_error != INVALID_HANDLE_VALUE)
                CloseHandle(nul_error);

            if(!created) {
                fprintf(stderr, "Error: failed to launch \"%s\", error: %lu\n", args[0], (unsigned long)GetLastError());
                if(!stdout_filepath.empty())
                    DeleteFileW(stdout_filepath.c_str());
                return -1;
            }

            CloseHandle(process_info.hThread);

            const pid_t pid = (pid_t)process_info.dwProcessId;
            if(daemonized) {
                CloseHandle(process_info.hProcess);
            } else {
                std::lock_guard<std::mutex> lock(process_mutex);
                process_handles[pid] = ProcessEntry{process_info.hProcess, process_info.dwProcessId};
            }

            if(read_fd) {
                // Delete the temporary file automatically when the UI closes
                // the read handle.
                const HANDLE read_handle = CreateFileW(stdout_filepath.c_str(), GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                    FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
                if(read_handle == INVALID_HANDLE_VALUE) {
                    DeleteFileW(stdout_filepath.c_str());
                } else {
                    const int fd = _open_osfhandle((intptr_t)read_handle, _O_RDONLY | _O_BINARY);
                    if(fd == -1)
                        CloseHandle(read_handle);
                    *read_fd = fd;
                }
            }

            return pid;
        }
    } // namespace

    bool exec_program_daemonized(const char **args, bool debug) {
        return spawn_program(args, nullptr, debug, true, -1) != -1;
    }

    bool exec_program_on_host_daemonized(const char **args, bool debug) {
        return exec_program_daemonized(args, debug);
    }

    pid_t exec_program(const char **args, int *read_fd, bool debug) {
        return spawn_program(args, read_fd, debug, false, -1);
    }

    pid_t exec_program_with_inherited_fd(const char **args, int inherited_fd, bool debug) {
        return spawn_program(args, nullptr, debug, false, inherited_fd);
    }

    int exec_program_get_stdout(const char **args, std::string &result, bool debug) {
        result.clear();
        int read_fd = -1;
        const pid_t process_id = exec_program(args, &read_fd, debug);
        if(process_id == -1)
            return -1;

        DWORD exit_code = (DWORD)-1;
        wait_process((DWORD)process_id, 5 * 60 * 1000, &exit_code);
        release_process_handle(process_id);

        if(read_fd != -1) {
            char buffer[8192];
            int bytes_read = 0;
            while((bytes_read = _read(read_fd, buffer, sizeof(buffer))) > 0)
                result.append(buffer, (size_t)bytes_read);
            close_program_pipe(read_fd);
        }

        result.erase(std::remove(result.begin(), result.end(), '\r'), result.end());

        return (int)exit_code;
    }

    int exec_program_on_host_get_stdout(const char **args, std::string &result, bool debug) {
        return exec_program_get_stdout(args, result, debug);
    }

    pid_t pidof(const char *process_name, pid_t ignore_pid) {
        if(!process_name || !*process_name)
            return -1;

        std::wstring wanted = utf8_to_wide(process_name);
        std::wstring wanted_with_exe = wanted;
        if(wanted_with_exe.size() < 4 || _wcsicmp(wanted_with_exe.c_str() + wanted_with_exe.size() - 4, L".exe") != 0)
            wanted_with_exe += L".exe";

        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if(snapshot == INVALID_HANDLE_VALUE)
            return -1;

        pid_t result = -1;
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        if(Process32FirstW(snapshot, &entry)) {
            do {
                if((pid_t)entry.th32ProcessID == ignore_pid)
                    continue;
                if(_wcsicmp(entry.szExeFile, wanted_with_exe.c_str()) == 0 || _wcsicmp(entry.szExeFile, wanted.c_str()) == 0) {
                    result = (pid_t)entry.th32ProcessID;
                    break;
                }
            } while(Process32NextW(snapshot, &entry));
        }
        CloseHandle(snapshot);
        return result;
    }

    bool wait_for_process_exit(pid_t pid, int timeout_ms) {
        if(pid <= 0)
            return true;
        /* Never block the UI forever; cap at 5 minutes. */
        DWORD wait_ms = timeout_ms < 0 ? 5 * 60 * 1000u
                                       : (DWORD)(timeout_ms > 5 * 60 * 1000 ? 5 * 60 * 1000 : timeout_ms);
        DWORD exit_code = 0;
        return wait_process((DWORD)pid, wait_ms, &exit_code);
    }

    void kill_process_after_timeout(pid_t pid, int timeout_ms) {
        if(!wait_for_process_exit(pid, timeout_ms)) {
            kill_process(pid);
            wait_for_process_exit(pid, 1000);
        }
        release_process_handle(pid);
    }

    bool process_is_running(pid_t pid) {
        if(pid <= 0)
            return false;

        HANDLE handle = NULL;
        bool owns_handle = false;
        {
            std::lock_guard<std::mutex> lock(process_mutex);
            ProcessEntry *entry = find_process_entry_locked(pid);
            if(entry && entry->handle) {
                if(!DuplicateHandle(GetCurrentProcess(), entry->handle,
                                    GetCurrentProcess(), &handle,
                                    SYNCHRONIZE, FALSE, 0))
                    handle = NULL;
                owns_handle = handle != NULL;
            }
        }
        if(!handle) {
            handle = open_process_handle((DWORD)pid);
            owns_handle = true;
        }
        if(!handle)
            return false;

        const DWORD wait_result = WaitForSingleObject(handle, 0);
        if(owns_handle)
            CloseHandle(handle);
        return wait_result == WAIT_TIMEOUT;
    }

    int process_get_exit_code(pid_t pid) {
        if(pid <= 0)
            return -1;
        DWORD exit_code = (DWORD)-1;
        const bool exited = wait_process((DWORD)pid, 0, &exit_code);
        release_process_handle(pid);
        return exited ? (int)exit_code : -1;
    }

    void terminate_process(pid_t pid) {
        if(pid <= 0)
            return;

        // Only terminate processes spawned and tracked by SourisGSR. Asking for
        // PROCESS_TERMINATE on arbitrary external PIDs trips anti-cheat systems.
        std::lock_guard<std::mutex> lock(process_mutex);
        if(process_handles.find(pid) == process_handles.end())
            return;

        HANDLE term_handle = OpenProcess(PROCESS_TERMINATE, FALSE, (DWORD)pid);
        if(term_handle) {
            TerminateProcess(term_handle, 1);
            CloseHandle(term_handle);
        }
    }

    void kill_process(pid_t pid) {
        terminate_process(pid);
    }

    void close_program_pipe(int fd) {
        if(fd == -1)
            return;
        _close(fd);
    }

    bool set_program_pipe_nonblocking(int) {
        // stdout is backed by a regular temporary file on Windows, so reads
        // return immediately with either data or EOF.
        return true;
    }
}

#else

#include "../include/Process.hpp"
#include <errno.h> // stderr
#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/prctl.h>
#include <limits.h>
#include <fcntl.h>
#include <dirent.h>
#include <stdlib.h>

#define PIPE_READ 0
#define PIPE_WRITE 1

namespace gsr {
    static void debug_print_args(const char **args) {
        fprintf(stderr, "sgsr-ui info: running command:");
        while(*args) {
            fprintf(stderr, " %s", *args);
            ++args;
        }
        fprintf(stderr, "\n");
    }

    static bool is_number(const char *str) {
        for(int i = 0; str[i]; ++i) {
            char c = str[i];
            if(c < '0' || c > '9')
                return false;
        }
        return true;
    }

    static int count_num_args(const char **args) {
        int num_args = 0;
        while(*args) {
            ++num_args;
            ++args;
        }
        return num_args;
    }

    bool exec_program_daemonized(const char **args, bool debug) {
        /* 1 argument */
        if(args[0] == nullptr)
            return false;

        if(debug)
            debug_print_args(args);

        const pid_t pid = vfork();
        if(pid == -1) {
            perror("Failed to vfork");
            return false;
        } else if(pid == 0) { /* child */
            setsid();
            signal(SIGHUP, SIG_IGN);

            // Daemonize child to make the parent the init process which will reap the zombie child
            const pid_t second_child = vfork();
            if(second_child == 0) { // child
                execvp(args[0], (char* const*)args);
                perror(args[0]);
                _exit(127);
            } else if(second_child != -1) {
                // TODO:
                _exit(0);
            }
        } else { /* parent */
            waitpid(pid, nullptr, 0);
        }

        return true;
    }

    bool exec_program_on_host_daemonized(const char **args, bool debug) {
        if(count_num_args(args) > 64 - 3) {
            fprintf(stderr, "Error: too many arguments when trying to launch \"%s\"\n", args[0]);
            return -1;
        }

        const bool inside_flatpak = getenv("FLATPAK_ID") != NULL;
        if(inside_flatpak) {
            // Assumes programs wont need more than 64 - 3 args
            const char *modified_args[64] = { "flatpak-spawn", "--host", "--" };
            for(int i = 3; i < 64; ++i) {
                const char *arg = args[i - 3];
                modified_args[i] = arg;
                if(!arg)
                    break;
            }
            return exec_program_daemonized(modified_args, debug);
        } else {
            return exec_program_daemonized(args, debug);
        }
    }

    [[noreturn]] static void exec_child_program(const char **args) {
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        execvp(args[0], (char* const*)args);
        perror(args[0]);
        _exit(127);
    }

    pid_t exec_program(const char **args, int *read_fd, bool debug) {
        if(read_fd)
            *read_fd = -1;

        /* 1 argument */
        if(args[0] == nullptr)
            return -1;

        int fds[2] = {-1, -1};
        if(pipe2(fds, O_CLOEXEC) == -1)
            return -1;

        if(debug)
            debug_print_args(args);

        const pid_t pid = vfork();
        if(pid == -1) {
            close(fds[PIPE_READ]);
            close(fds[PIPE_WRITE]);
            perror("Failed to vfork");
            return -1;
        } else if(pid == 0) { /* child */
            dup2(fds[PIPE_WRITE], STDOUT_FILENO);
            close(fds[PIPE_READ]);
            close(fds[PIPE_WRITE]);
            exec_child_program(args);
        } else { /* parent */
            close(fds[PIPE_WRITE]);
            if(read_fd)
                *read_fd = fds[PIPE_READ];
            else
                close(fds[PIPE_READ]);
            return pid;
        }
    }

    pid_t exec_program_with_inherited_fd(const char **args, int inherited_fd, bool debug) {
        if(args[0] == nullptr)
            return -1;

        if(debug)
            debug_print_args(args);

        const pid_t pid = vfork();
        if(pid == -1) {
            perror("Failed to vfork");
            return -1;
        } else if(pid == 0) {
            fcntl(inherited_fd, F_SETFD, 0);
            exec_child_program(args);
        }
        return pid;
    }

    int exec_program_get_stdout(const char **args, std::string &result, bool debug) {
        result.clear();
        int read_fd = -1;
        const pid_t process_id = exec_program(args, &read_fd, debug);
        if(process_id == -1)
            return -1;

        int exit_status = 0;
        char buffer[8192];
        for(;;) {
            ssize_t bytes_read = read(read_fd, buffer, sizeof(buffer));
            if(bytes_read == 0) {
                break;
            } else if(bytes_read == -1) {
                fprintf(stderr, "Failed to read from pipe to program %s, error: %s\n", args[0], strerror(errno));
                exit_status = -1;
                break;
            }
            result.append(buffer, bytes_read);
        }

        if(exit_status != 0)
            kill(process_id, SIGKILL);

        int status = 0;
        if(waitpid(process_id, &status, 0) == -1) {
            perror("waitpid failed");
            exit_status = -1;
        }

        if(!WIFEXITED(status))
            exit_status = -1;

        if(exit_status == 0)
            exit_status = WEXITSTATUS(status);

        close(read_fd);
        return exit_status;
    }

    int exec_program_on_host_get_stdout(const char **args, std::string &result, bool debug) {
        if(count_num_args(args) > 64 - 3) {
            fprintf(stderr, "Error: too many arguments when trying to launch \"%s\"\n", args[0]);
            return -1;
        }

        const bool inside_flatpak = getenv("FLATPAK_ID") != NULL;
        if(inside_flatpak) {
            // Assumes programs wont need more than 64 - 3 args
            const char *modified_args[64] = { "flatpak-spawn", "--host", "--" };
            for(int i = 3; i < 64; ++i) {
                const char *arg = args[i - 3];
                modified_args[i] = arg;
                if(!arg)
                    break;
            }
            return exec_program_get_stdout(modified_args, result, debug);
        } else {
            return exec_program_get_stdout(args, result, debug);
        }
    }

    static const char *get_basename(const char *path, int size) {
        for(int i = size - 1; i >= 0; --i) {
            if(path[i] == '/')
                return path + i + 1;
        }
        return path;
    }

    // |output_buffer| should be at least PATH_MAX in size
    bool read_cmdline_arg0(const char *filepath, char *output_buffer, int output_buffer_size) {
        output_buffer[0] = '\0';

        const char *arg0_start = NULL;
        const char *arg0_end = NULL;
        int arg0_size = 0;
        int fd = open(filepath, O_RDONLY);
        if(fd == -1)
            return false;

        char buffer[PATH_MAX];
        ssize_t bytes_read = read(fd, buffer, sizeof(buffer));
        if(bytes_read == -1)
            goto err;

        arg0_start = buffer;
        arg0_end = (const char*)memchr(arg0_start, '\0', bytes_read);
        if(!arg0_end)
            goto err;

        arg0_start = get_basename(arg0_start, arg0_end - arg0_start);
        arg0_size = arg0_end - arg0_start;
        if(arg0_size + 1 <= output_buffer_size) {
            memcpy(output_buffer, arg0_start, arg0_size);
            output_buffer[arg0_size] = '\0';
            close(fd);
            return true;
        }

        err:
        close(fd);
        return false;
    }

    pid_t pidof(const char *process_name, pid_t ignore_pid) {
        pid_t result = -1;
        DIR *dir = opendir("/proc");
        if(!dir)
            return -1;

        char cmdline_filepath[PATH_MAX];
        char arg0[PATH_MAX];

        struct dirent *entry;
        while((entry = readdir(dir)) != NULL) {
            if(!is_number(entry->d_name))
                continue;

            snprintf(cmdline_filepath, sizeof(cmdline_filepath), "/proc/%s/cmdline", entry->d_name);
            if(read_cmdline_arg0(cmdline_filepath, arg0, sizeof(arg0)) && strcmp(process_name, arg0) == 0) {
                const pid_t pid = atoi(entry->d_name);
                if(pid != ignore_pid) {
                    result = pid;
                    break;
                }
            }
        }

        closedir(dir);
        return result;
    }

    bool wait_for_process_exit(pid_t pid, int timeout_ms) {
        for(int waited_ms = 0; waited_ms < timeout_ms; waited_ms += 10) {
            const pid_t result = waitpid(pid, nullptr, WNOHANG);
            if(result == pid || (result == -1 && errno == ECHILD))
                return true;
            usleep(10 * 1000);
        }
        return false;
    }

    void kill_process_after_timeout(pid_t pid, int timeout_ms) {
        if(wait_for_process_exit(pid, timeout_ms))
            return;

        kill(pid, SIGKILL);
        while(waitpid(pid, nullptr, 0) == -1 && errno == EINTR) {}
    }

    bool process_is_running(pid_t pid) {
        if(pid <= 0)
            return false;
        const pid_t result = waitpid(pid, nullptr, WNOHANG);
        return result == 0;
    }

    int process_get_exit_code(pid_t pid) {
        int status = 0;
        const pid_t result = waitpid(pid, &status, WNOHANG);
        if(result != pid)
            return -1;
        return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }

    void terminate_process(pid_t pid) {
        if(pid > 0)
            kill(pid, SIGTERM);
    }

    void kill_process(pid_t pid) {
        if(pid > 0)
            kill(pid, SIGKILL);
    }

    void close_program_pipe(int fd) {
        if(fd != -1)
            close(fd);
    }

    bool set_program_pipe_nonblocking(int fd) {
        const int flags = fcntl(fd, F_GETFL);
        return flags != -1 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) != -1;
    }
}

#endif
