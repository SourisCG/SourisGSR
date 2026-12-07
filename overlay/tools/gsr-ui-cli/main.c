#include <limits.h>
#include <stdio.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <errno.h>

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <afunix.h>
#include <windows.h>

#pragma comment(lib, "ws2_32.lib")

typedef SOCKET socket_handle;
#define INVALID_SOCKET_HANDLE INVALID_SOCKET

static void close_socket(socket_handle socket_fd) {
    closesocket(socket_fd);
}

static const char *socket_error_string(void) {
    static char message[256];
    const int error = WSAGetLastError();
    message[0] = '\0';
    FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, (DWORD)error,
                   0, message, (DWORD)sizeof(message), NULL);
    if (message[0] == '\0')
        snprintf(message, sizeof(message), "winsock error %d", error);
    return message;
}

static bool build_socket_address(const char *name, struct sockaddr_un *addr, socklen_t *addrlen_out) {
    char dir[MAX_PATH];
    DWORD length = GetEnvironmentVariableA("TEMP", dir, (DWORD)sizeof(dir));
    if (length == 0 || length >= sizeof(dir)) {
        if (GetTempPathA((DWORD)sizeof(dir), dir) == 0)
            snprintf(dir, sizeof(dir), ".");
    }

    char path[MAX_PATH];
    const int path_len = snprintf(path, sizeof(path), "%s\\%s.sock", dir, name);
    if (path_len <= 0 || (size_t)path_len >= sizeof(addr->sun_path))
        return false;

    memset(addr, 0, sizeof(*addr));
    addr->sun_family = AF_UNIX;
    memcpy(addr->sun_path, path, (size_t)path_len + 1);
    *addrlen_out = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + (size_t)path_len + 1);
    return true;
}

static void sleep_ms(unsigned int milliseconds) {
    Sleep(milliseconds);
}

#else

#include <unistd.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>

typedef int socket_handle;
#define INVALID_SOCKET_HANDLE (-1)

static void close_socket(socket_handle socket_fd) {
    close(socket_fd);
}

static const char *socket_error_string(void) {
    return strerror(errno);
}

static bool build_socket_address(const char *name, struct sockaddr_un *addr, socklen_t *addrlen_out) {
    char dir[PATH_MAX];
    const char *runtime_dir = getenv("XDG_RUNTIME_DIR");
    if(runtime_dir)
        snprintf(dir, sizeof(dir), "%s", runtime_dir);
    else
        snprintf(dir, sizeof(dir), "/run/user/%d", geteuid());

    if(access(dir, F_OK) != 0)
        snprintf(dir, sizeof(dir), "/tmp");

    /* Stay human-readable so the name shows up sensibly in
        /proc/net/unix and `ss -xa`. Abstract names print with the
        leading NUL rendered as '@'. */
    char path[PATH_MAX];
    const int path_len = snprintf(path, sizeof(path), "%s/%s", dir, name);
    if(path_len <= 0)
        return false;
    /* Need room for the leading NUL byte plus path_len bytes of name. */
    if((size_t)path_len + 1 > sizeof(addr->sun_path))
        return false;

    memset(addr, 0, sizeof(*addr));
    addr->sun_family = AF_UNIX;
    addr->sun_path[0] = '\0';
    memcpy(addr->sun_path + 1, path, (size_t)path_len);
    *addrlen_out = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + (size_t)path_len);
    return true;
}

static void sleep_ms(unsigned int milliseconds) {
    usleep(milliseconds * 1000);
}

#endif

/* Assumes |str| size is less than 256 */
static void file_write_all(socket_handle file_fd, const char *str) {
    char command[256];
    const int command_size = snprintf(command, sizeof(command), "%s\n", str);
    if(command_size >= (int)sizeof(command)) {
        fprintf(stderr, "Error: command too long: %s\n", str);
        return;
    }

    int offset = 0;
    while(offset < command_size) {
#ifdef _WIN32
        const int bytes_written = send(file_fd, command + offset, command_size - offset, 0);
        if(bytes_written == SOCKET_ERROR) {
            const int error = WSAGetLastError();
            if(error == WSAEWOULDBLOCK) {
                fd_set write_fds;
                FD_ZERO(&write_fds);
                FD_SET(file_fd, &write_fds);
                struct timeval timeout = { 3, 0 };
                if(select(0, NULL, &write_fds, NULL, &timeout) <= 0)
                    return;
                continue;
            }
            if(error == WSAEINTR)
                continue;
            return;
        }
#else
        const ssize_t bytes_written = write(file_fd, command + offset, (size_t)(command_size - offset));
        if(bytes_written < 0) {
            if(errno == EINTR)
                continue;
            return;
        }
#endif
        if(bytes_written > 0)
            offset += bytes_written;
    }
}

/* Returns false on timeout, error or if the connection was closed before a newline was received */
static bool file_read_line(socket_handle file_fd, char *buffer, size_t buffer_size) {
    const int timeout_ms = 3000;
    size_t offset = 0;
    while(offset < buffer_size - 1) {
        int bytes_read = 0;
#ifdef _WIN32
        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(file_fd, &read_fds);
        struct timeval timeout = { timeout_ms / 1000, (timeout_ms % 1000) * 1000 };
        if(select(0, &read_fds, NULL, NULL, &timeout) <= 0)
            return false;

        bytes_read = recv(file_fd, buffer + offset, (int)(buffer_size - 1 - offset), 0);
        if(bytes_read == SOCKET_ERROR) {
            const int error = WSAGetLastError();
            if(error == WSAEINTR || error == WSAEWOULDBLOCK)
                continue;
            return false;
        }
#else
        struct pollfd poll_fd = { file_fd, POLLIN, 0 };
        if(poll(&poll_fd, 1, timeout_ms) <= 0)
            return false;

        const ssize_t result = read(file_fd, buffer + offset, buffer_size - 1 - offset);
        if(result < 0) {
            if(errno == EINTR || errno == EWOULDBLOCK)
                continue;
            return false;
        }
        bytes_read = (int)result;
#endif
        if(bytes_read == 0)
            return false;

        const char *newline_p = memchr(buffer + offset, '\n', (size_t)bytes_read);
        offset += (size_t)bytes_read;
        if(newline_p) {
            buffer[newline_p - buffer + 1] = '\0';
            return true;
        }
    }
    return false;
}

static void usage(void) {
    printf("usage: sgsr-ui-cli <command>\n");
    printf("Run commands on the running sgsr-ui instance.\n");
    printf("\n");
    printf("COMMANDS:\n");
    printf("  toggle-show\n");
    printf("      Show/hide the UI.\n");
    printf("  toggle-record\n");
    printf("      Start/stop recording.\n");
    printf("  start-record\n");
    printf("      Start recording. Does nothing if recording is already running.\n");
    printf("  stop-record\n");
    printf("      Stop recording. Does nothing if recording is not running.\n");
    printf("  toggle-pause\n");
    printf("      Pause/unpause recording. Only applies to regular recording.\n");
    printf("  toggle-record-region\n");
    printf("      Start/stop recording a region.\n");
    printf("  toggle-record-window\n");
    printf("      Start/stop recording a window (or desktop portal on Wayland).\n");
    printf("  toggle-stream\n");
    printf("      Start/stop streaming.\n");
    printf("  start-stream\n");
    printf("      Start streaming. Does nothing if streaming is already running.\n");
    printf("  stop-stream\n");
    printf("      Stop streaming. Does nothing if streaming is not running.\n");
    printf("  toggle-replay\n");
    printf("      Start/stop replay.\n");
    printf("  start-replay\n");
    printf("      Start replay. Does nothing if replay is already running.\n");
    printf("  stop-replay\n");
    printf("      Stop replay. Does nothing if replay is not running.\n");
    printf("  replay-save\n");
    printf("      Save replay.\n");
    printf("  replay-save-1-min\n");
    printf("      Save 1 minute replay.\n");
    printf("  replay-save-10-min\n");
    printf("      Save 10 minute replay.\n");
    printf("  take-screenshot\n");
    printf("      Take a screenshot.\n");
    printf("  take-screenshot-region\n");
    printf("      Take a screenshot of a region.\n");
    printf("  take-screenshot-window\n");
    printf("      Take a screenshot of a window (or desktop portal on Wayland).\n");
    printf("  reload-config\n");
    printf("      Reloads the config.\n");
    printf("  quit\n");
    printf("      Close the running sgsr-ui instance.\n");
    printf("  status\n");
    printf("      Prints \"running\" and exits with 0 if sgsr-ui is running, otherwise prints \"not running\" and exits with 1.\n");
    printf("  recording-status\n");
    printf("      Prints the active recording types separated by a space, for example \"replay record\". The possible types are \"replay\", \"record\" and \"stream\".\n");
    printf("      Prints \"idle\" if nothing is running. Prints \"not running\" and exits with 1 if sgsr-ui is not running.\n");
    printf("\n");
    printf("EXAMPLES:\n");
    printf("  sgsr-ui-cli toggle-show\n");
    printf("  sgsr-ui-cli toggle-record\n");
    exit(1);
}

static bool is_valid_command(const char *command) {
    const char *commands[] = {
        "toggle-show",
        "toggle-record",
        "start-record",
        "stop-record",
        "toggle-pause",
        "toggle-record-region",
        "toggle-record-window",
        "toggle-stream",
        "start-stream",
        "stop-stream",
        "toggle-replay",
        "start-replay",
        "stop-replay",
        "replay-save",
        "replay-save-1-min",
        "replay-save-10-min",
        "take-screenshot",
        "take-screenshot-region",
        "take-screenshot-window",
        "reload-config",
        "quit",
        "status",
        "recording-status",
        NULL
    };

    for(int i = 0; commands[i]; ++i) {
        if(strcmp(command, commands[i]) == 0)
            return true;
    }

    return false;
}

/* Returns INVALID_SOCKET_HANDLE on failure */
static socket_handle connect_to_gsr_ui(void) {
    struct sockaddr_un addr;
    socklen_t addrlen = 0;
    if(!build_socket_address("sgsr-ui", &addr, &addrlen)) {
        fprintf(stderr, "Error: socket name too long\n");
        exit(2);
    }

#ifdef _WIN32
    const socket_handle socket_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if(socket_fd == INVALID_SOCKET_HANDLE) {
        fprintf(stderr, "Error: failed to create socket\n");
        exit(2);
    }
    u_long nonblocking = 1;
    ioctlsocket(socket_fd, FIONBIO, &nonblocking);
#else
    const socket_handle socket_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if(socket_fd <= 0) {
        fprintf(stderr, "Error: failed to create socket\n");
        exit(2);
    }
#endif

#ifdef _WIN32
    if(connect(socket_fd, (struct sockaddr*)&addr, addrlen) == 0)
        return socket_fd;

    int err = WSAGetLastError();
    if(err == WSAEWOULDBLOCK) {
        fd_set write_fds, except_fds;
        FD_ZERO(&write_fds);
        FD_ZERO(&except_fds);
        FD_SET(socket_fd, &write_fds);
        FD_SET(socket_fd, &except_fds);
        struct timeval timeout = { 1, 0 };
        const int sel = select(0, NULL, &write_fds, &except_fds, &timeout);
        if(sel > 0 && FD_ISSET(socket_fd, &write_fds) && !FD_ISSET(socket_fd, &except_fds)) {
            int so_err = 0;
            int so_len = (int)sizeof(so_err);
            if(getsockopt(socket_fd, SOL_SOCKET, SO_ERROR, (char*)&so_err, &so_len) == 0 && so_err == 0)
                return socket_fd;
            err = so_err ? so_err : WSAECONNREFUSED;
        } else {
            err = WSAECONNREFUSED;
        }
    }
    close_socket(socket_fd);
    WSASetLastError(err);
    return INVALID_SOCKET_HANDLE;
#else
    for(int waited_ms = 0;; waited_ms += 10) {
        if(connect(socket_fd, (struct sockaddr*)&addr, addrlen) == 0)
            return socket_fd;

        const int err = errno;
        if(err == EWOULDBLOCK) {
            sleep_ms(10);
            continue;
        }
        close_socket(socket_fd);
        errno = err;
        return INVALID_SOCKET_HANDLE;
    }
#endif
}

int main(int argc, char **argv) {
#ifdef _WIN32
    WSADATA wsa_data;
    if(WSAStartup(MAKEWORD(2, 2), &wsa_data) != 0) {
        fprintf(stderr, "Error: failed to initialize winsock\n");
        return 2;
    }
#endif

    if(argc != 2) {
        printf("Error: expected 1 argument, %d provided\n", argc - 1);
        usage();
    }

    const char *command = argv[1];
    if(strcmp(command, "-h") == 0 || strcmp(command, "--help") == 0)
        usage();

    if(!is_valid_command(command)) {
        fprintf(stderr, "Error: invalid command: \"%s\"\n", command);
        usage();
    }

    const socket_handle socket_fd = connect_to_gsr_ui();

    if(strcmp(command, "status") == 0) {
        if(socket_fd == INVALID_SOCKET_HANDLE) {
            printf("not running\n");
            return 1;
        }

        close_socket(socket_fd);
        printf("running\n");
        return 0;
    }

    if(strcmp(command, "recording-status") == 0) {
        if(socket_fd == INVALID_SOCKET_HANDLE) {
            printf("not running\n");
            return 1;
        }

        file_write_all(socket_fd, command);
        char response[256];
        if(!file_read_line(socket_fd, response, sizeof(response))) {
            fprintf(stderr, "Error: failed to get recording status from sgsr-ui\n");
            close_socket(socket_fd);
            return 2;
        }

        close_socket(socket_fd);
        fputs(response, stdout);
        return 0;
    }

    if(socket_fd == INVALID_SOCKET_HANDLE) {
        fprintf(stderr, "Error: failed to connect, error: %s. Maybe sgsr-ui is not running?\n", socket_error_string());
        exit(2);
    }

    file_write_all(socket_fd, command);
    close_socket(socket_fd);
    return 0;
}
