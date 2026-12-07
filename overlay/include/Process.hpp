#pragma once

#ifdef _WIN32
#include "Win32Compat.hpp"
#else
#include <sys/types.h>
#endif
#include <string>

namespace gsr {
    enum class GsrMode {
        Replay,
        Record,
        Stream,
        Unknown
    };

    // Arguments ending with NULL
    bool exec_program_daemonized(const char **args, bool debug = true);
    // Arguments ending with NULL.
    // This works the same as |exec_program_get_stdout|, except on flatpak where this runs the program on the
    // host machine with flatpak-spawn --host.
    bool exec_program_on_host_daemonized(const char **args, bool debug = true);
    // Arguments ending with NULL. |read_fd| can be NULL
    pid_t exec_program(const char **args, int *read_fd, bool debug = true);
    pid_t exec_program_with_inherited_fd(const char **args, int inherited_fd, bool debug = true);
    // Arguments ending with NULL. Returns the exit status of the program or -1 on error
    int exec_program_get_stdout(const char **args, std::string &result, bool debug = true);
    // Arguments ending with NULL. Returns the exit status of the program or -1 on error.
    // This works the same as |exec_program_get_stdout|, except on flatpak where this runs the program on the
    // host machine with flatpak-spawn --host.
    int exec_program_on_host_get_stdout(const char **args, std::string &result, bool debug = true);
    pid_t pidof(const char *process_name, pid_t ignore_pid);
    bool wait_for_process_exit(pid_t pid, int timeout_ms);
    void kill_process_after_timeout(pid_t pid, int timeout_ms);

    /* Portable helpers used by the UI on Windows as well. */
    // Returns true while the process exists. On POSIX this is a non-blocking waitpid.
    bool process_is_running(pid_t pid);
    // Returns the process exit code, or -1 if it couldn't be determined.
    int process_get_exit_code(pid_t pid);
    // Asks the process to terminate (SIGTERM / TerminateProcess).
    void terminate_process(pid_t pid);
    // Forces the process to terminate (SIGKILL / TerminateProcess).
    void kill_process(pid_t pid);
    // Closes a pipe/file descriptor returned by exec_program and releases its
    // resources (on Windows stdout is backed by a temporary file).
    void close_program_pipe(int fd);
    // Makes reads from |fd| non-blocking / returns EOF when no data is ready.
    bool set_program_pipe_nonblocking(int fd);
}
