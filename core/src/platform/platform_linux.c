#include "../../include/platform/platform.h"

#if defined(SOURIS_OS_LINUX)

#define _GNU_SOURCE
#include <time.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <dlfcn.h>
#include <pthread.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/un.h>

/* -------------------------------------------------------------------------- */
/* Timing & Sleep                                                             */
/* -------------------------------------------------------------------------- */
double platform_clock_get_monotonic_seconds(void) {
    struct timespec ts;
    ts.tv_sec = 0;
    ts.tv_nsec = 0;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 0.000000001;
}

void platform_usleep(uint64_t microseconds) {
    struct timespec req;
    req.tv_sec = (time_t)(microseconds / 1000000);
    req.tv_nsec = (long)((microseconds % 1000000) * 1000);
    nanosleep(&req, NULL);
}

void platform_sleep_seconds(double seconds) {
    if (seconds <= 0.0)
        return;
    uint64_t microseconds = (uint64_t)(seconds * 1000000.0 + 0.999);
    if (microseconds < 1)
        microseconds = 1;
    platform_usleep(microseconds);
}

/* -------------------------------------------------------------------------- */
/* Random Numbers                                                             */
/* -------------------------------------------------------------------------- */
bool platform_get_random_characters(char *buffer, int buffer_size, const char *alphabet, size_t alphabet_size) {
    if (!buffer || buffer_size <= 0 || !alphabet || alphabet_size == 0)
        return false;

    if (getrandom(buffer, buffer_size, 0) < buffer_size) {
        /* Fallback if getrandom fails */
        for (int i = 0; i < buffer_size; ++i) {
            buffer[i] = alphabet[rand() % alphabet_size];
        }
        return true;
    }

    for (int i = 0; i < buffer_size; ++i) {
        unsigned char c = (unsigned char)buffer[i];
        buffer[i] = alphabet[c % alphabet_size];
    }
    return true;
}

bool platform_get_random_characters_standard(char *buffer, int buffer_size) {
    static const char *std_alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    return platform_get_random_characters(buffer, buffer_size, std_alphabet, 62);
}

/* -------------------------------------------------------------------------- */
/* File System & Paths                                                        */
/* -------------------------------------------------------------------------- */
int platform_mkdir_recursive(const char *path) {
    if (!path || !path[0]) return -1;
    char temp[4096];
    strncpy(temp, path, sizeof(temp) - 1);
    temp[sizeof(temp) - 1] = '\0';

    char *p = temp;
    if (temp[0] == '/') p = temp + 1;

    while (*p) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(temp, 0755) != 0 && errno != EEXIST) {
                return -1;
            }
            *p = '/';
        }
        p++;
    }
    if (mkdir(temp, 0755) != 0 && errno != EEXIST) {
        return -1;
    }
    return 0;
}

bool platform_dirname(const char *path, char *out_dir, size_t max_len) {
    if (!path || !out_dir || max_len == 0) return false;
    strncpy(out_dir, path, max_len - 1);
    out_dir[max_len - 1] = '\0';

    char *last_slash = strrchr(out_dir, '/');
    if (!last_slash) {
        strncpy(out_dir, ".", max_len);
        return true;
    }
    if (last_slash == out_dir) {
        out_dir[1] = '\0';
        return true;
    }
    *last_slash = '\0';
    return true;
}

bool platform_get_user_videos_dir(char *out_path, size_t max_len) {
    if (!out_path || max_len == 0) return false;
    const char *xdg_videos = getenv("XDG_VIDEOS_DIR");
    if (xdg_videos && xdg_videos[0]) {
        snprintf(out_path, max_len, "%s/SourisGSR", xdg_videos);
    } else {
        const char *home = getenv("HOME");
        if (home) {
            snprintf(out_path, max_len, "%s/Videos/SourisGSR", home);
        } else {
            snprintf(out_path, max_len, "/tmp/SourisGSR");
        }
    }
    platform_mkdir_recursive(out_path);
    return true;
}

bool platform_get_user_config_dir(char *out_path, size_t max_len) {
    if (!out_path || max_len == 0) return false;
    const char *xdg_config = getenv("XDG_CONFIG_HOME");
    if (xdg_config && xdg_config[0]) {
        snprintf(out_path, max_len, "%s/sourisgsr", xdg_config);
    } else {
        const char *home = getenv("HOME");
        if (home) {
            snprintf(out_path, max_len, "%s/.config/sourisgsr", home);
        } else {
            snprintf(out_path, max_len, "/tmp/sourisgsr");
        }
    }
    platform_mkdir_recursive(out_path);
    return true;
}

/* -------------------------------------------------------------------------- */
/* Dynamic Library Loading                                                    */
/* -------------------------------------------------------------------------- */
void* platform_dlopen(const char *filename) {
    return dlopen(filename, RTLD_LAZY);
}

void* platform_dlsym(void *handle, const char *symbol) {
    return dlsym(handle, symbol);
}

void platform_dlclose(void *handle) {
    if (handle) dlclose(handle);
}

/* -------------------------------------------------------------------------- */
/* Threads & Synchronization                                                  */
/* -------------------------------------------------------------------------- */
bool platform_thread_create(platform_thread_t *thread, platform_thread_func func, void *arg) {
    if (!thread || !func) return false;
    return pthread_create(thread, NULL, func, arg) == 0;
}

bool platform_thread_join(platform_thread_t thread, void **retval) {
    return pthread_join(thread, retval) == 0;
}

void platform_mutex_init(platform_mutex_t *mutex) {
    if (mutex) pthread_mutex_init(mutex, NULL);
}

void platform_mutex_lock(platform_mutex_t *mutex) {
    if (mutex) pthread_mutex_lock(mutex);
}

void platform_mutex_unlock(platform_mutex_t *mutex) {
    if (mutex) pthread_mutex_unlock(mutex);
}

void platform_mutex_destroy(platform_mutex_t *mutex) {
    if (mutex) pthread_mutex_destroy(mutex);
}

void platform_condvar_init(platform_condvar_t *condvar) {
    if (condvar) pthread_cond_init(condvar, NULL);
}

bool platform_condvar_wait(platform_condvar_t *condvar, platform_mutex_t *mutex, int timeout_ms) {
    if (!condvar || !mutex) return false;
    if (timeout_ms <= 0)
        return pthread_cond_wait(condvar, mutex) == 0;

    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += timeout_ms / 1000;
    deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec += 1;
        deadline.tv_nsec -= 1000000000L;
    }
    return pthread_cond_timedwait(condvar, mutex, &deadline) == 0;
}

void platform_condvar_signal(platform_condvar_t *condvar) {
    if (condvar) pthread_cond_signal(condvar);
}

void platform_condvar_broadcast(platform_condvar_t *condvar) {
    if (condvar) pthread_cond_broadcast(condvar);
}

void platform_condvar_destroy(platform_condvar_t *condvar) {
    if (condvar) pthread_cond_destroy(condvar);
}

bool platform_thread_begin_mmcss(const char *task_name, platform_mmcss_token *token) {
    (void)task_name;
    if (token) *token = 0;
    return false;
}

void platform_thread_end_mmcss(platform_mmcss_token *token) {
    if (token) *token = 0;
}

bool platform_process_boost_capture_priority(void) {
    return true;
}

bool platform_process_set_gpu_priority_high(void) {
    return true;
}

/* -------------------------------------------------------------------------- */
/* Console & Process Signals                                                  */
/* -------------------------------------------------------------------------- */
static platform_ctrl_handler_t g_ctrl_handler = NULL;

static void sigint_handler(int sig) {
    (void)sig;
    if (g_ctrl_handler) {
        g_ctrl_handler();
    }
}

void platform_set_ctrl_c_handler(platform_ctrl_handler_t handler) {
    g_ctrl_handler = handler;
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handler ? sigint_handler : SIG_DFL;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
}

/* -------------------------------------------------------------------------- */
/* Local IPC Sockets (AF_UNIX)                                                */
/* -------------------------------------------------------------------------- */
bool platform_ipc_init(void) { return true; }
void platform_ipc_cleanup(void) {}

platform_socket_t platform_ipc_server_create(const char *socket_path) {
    if (!socket_path) return SOURIS_INVALID_SOCKET;
    unlink(socket_path);

    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s < 0) return SOURIS_INVALID_SOCKET;

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, socket_path, sizeof(addr.sun_path) - 1);

    if (bind(s, (struct sockaddr*)&addr, sizeof(addr)) != 0) {
        close(s);
        return SOURIS_INVALID_SOCKET;
    }

    if (listen(s, 5) != 0) {
        close(s);
        unlink(socket_path);
        return SOURIS_INVALID_SOCKET;
    }

    return s;
}

platform_socket_t platform_ipc_server_accept(platform_socket_t server_sock) {
    if (server_sock == SOURIS_INVALID_SOCKET) return SOURIS_INVALID_SOCKET;
    int s = accept(server_sock, NULL, NULL);
    return s < 0 ? SOURIS_INVALID_SOCKET : s;
}

platform_socket_t platform_ipc_client_connect(const char *socket_path) {
    if (!socket_path) return SOURIS_INVALID_SOCKET;
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s < 0) return SOURIS_INVALID_SOCKET;

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, socket_path, sizeof(addr.sun_path) - 1);

    if (connect(s, (struct sockaddr*)&addr, sizeof(addr)) != 0) {
        close(s);
        return SOURIS_INVALID_SOCKET;
    }

    return s;
}

int platform_ipc_send(platform_socket_t sock, const void *buf, size_t len) {
    if (sock == SOURIS_INVALID_SOCKET || !buf) return -1;
    return send(sock, buf, len, 0);
}

int platform_ipc_recv(platform_socket_t sock, void *buf, size_t len) {
    if (sock == SOURIS_INVALID_SOCKET || !buf) return -1;
    return recv(sock, buf, len, 0);
}

void platform_ipc_close(platform_socket_t sock) {
    if (sock != SOURIS_INVALID_SOCKET) {
        close(sock);
    }
}

void platform_ipc_unlink(const char *socket_path) {
    if (socket_path) {
        unlink(socket_path);
    }
}

#endif /* SOURIS_OS_LINUX */
