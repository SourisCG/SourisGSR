#ifndef SOURIS_PLATFORM_H
#define SOURIS_PLATFORM_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------- */
/* OS Detection & Basic Types                                                 */
/* -------------------------------------------------------------------------- */
#if defined(_WIN32) || defined(_WIN64)
    #define SOURIS_OS_WINDOWS 1
#elif defined(__linux__)
    #define SOURIS_OS_LINUX 1
#else
    #error "Unsupported operating system"
#endif

#if defined(SOURIS_OS_WINDOWS)
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
    typedef HANDLE platform_thread_t;
    typedef CRITICAL_SECTION platform_mutex_t;
    typedef uintptr_t platform_socket_t;
    #define SOURIS_INVALID_SOCKET ((platform_socket_t)(~0))
#else
    #include <pthread.h>
    typedef pthread_t platform_thread_t;
    typedef pthread_mutex_t platform_mutex_t;
    typedef int platform_socket_t;
    #define SOURIS_INVALID_SOCKET (-1)
#endif

/* -------------------------------------------------------------------------- */
/* Timing & Sleep                                                             */
/* -------------------------------------------------------------------------- */
double platform_clock_get_monotonic_seconds(void);
void platform_usleep(uint64_t microseconds);

/* -------------------------------------------------------------------------- */
/* Random numbers                                                             */
/* -------------------------------------------------------------------------- */
bool platform_get_random_characters(char *buffer, int buffer_size, const char *alphabet, size_t alphabet_size);
bool platform_get_random_characters_standard(char *buffer, int buffer_size);

/* -------------------------------------------------------------------------- */
/* File System & Paths                                                        */
/* -------------------------------------------------------------------------- */
int platform_mkdir_recursive(const char *path);
bool platform_dirname(const char *path, char *out_dir, size_t max_len);
bool platform_get_user_videos_dir(char *out_path, size_t max_len);
bool platform_get_user_config_dir(char *out_path, size_t max_len);

/* -------------------------------------------------------------------------- */
/* Dynamic Library Loading                                                    */
/* -------------------------------------------------------------------------- */
void* platform_dlopen(const char *filename);
void* platform_dlsym(void *handle, const char *symbol);
void  platform_dlclose(void *handle);

/* -------------------------------------------------------------------------- */
/* Threads & Synchronization                                                  */
/* -------------------------------------------------------------------------- */
typedef void* (*platform_thread_func)(void *arg);

bool platform_thread_create(platform_thread_t *thread, platform_thread_func func, void *arg);
bool platform_thread_join(platform_thread_t thread, void **retval);

void platform_mutex_init(platform_mutex_t *mutex);
void platform_mutex_lock(platform_mutex_t *mutex);
void platform_mutex_unlock(platform_mutex_t *mutex);
void platform_mutex_destroy(platform_mutex_t *mutex);

/* -------------------------------------------------------------------------- */
/* Console & Process Signals                                                  */
/* -------------------------------------------------------------------------- */
typedef void (*platform_ctrl_handler_t)(void);
void platform_set_ctrl_c_handler(platform_ctrl_handler_t handler);

/* -------------------------------------------------------------------------- */
/* Local IPC Sockets (AF_UNIX)                                                */
/* -------------------------------------------------------------------------- */
bool platform_ipc_init(void);
void platform_ipc_cleanup(void);
platform_socket_t platform_ipc_server_create(const char *socket_path);
platform_socket_t platform_ipc_server_accept(platform_socket_t server_sock);
platform_socket_t platform_ipc_client_connect(const char *socket_path);
int platform_ipc_send(platform_socket_t sock, const void *buf, size_t len);
int platform_ipc_recv(platform_socket_t sock, void *buf, size_t len);
void platform_ipc_close(platform_socket_t sock);
void platform_ipc_unlink(const char *socket_path);

#ifdef __cplusplus
}
#endif

#endif /* SOURIS_PLATFORM_H */
