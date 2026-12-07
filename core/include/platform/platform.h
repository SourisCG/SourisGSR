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
    typedef CONDITION_VARIABLE platform_condvar_t;
    typedef uintptr_t platform_socket_t;
    /* MMCSS token: the task handle returned by AvSetMmThreadCharacteristicsW.
       A null handle means MMCSS was unavailable and the caller should keep
       running with just the OS fallback priority. */
    typedef HANDLE platform_mmcss_token;
    #define SOURIS_INVALID_SOCKET ((platform_socket_t)(~0))
#else
    #include <pthread.h>
    typedef pthread_t platform_thread_t;
    typedef pthread_mutex_t platform_mutex_t;
    typedef pthread_cond_t platform_condvar_t;
    typedef int platform_mmcss_token;
    #define SOURIS_INVALID_SOCKET (-1)
#endif

/* -------------------------------------------------------------------------- */
/* Timing & Sleep                                                             */
/* -------------------------------------------------------------------------- */
double platform_clock_get_monotonic_seconds(void);
void platform_usleep(uint64_t microseconds);
/* High resolution sleep. On Windows this uses a waitable timer created with
   CREATE_WAITABLE_TIMER_HIGH_RESOLUTION so the recorder can pace frames
   without raising the process-global timer resolution (timeBeginPeriod). */
void platform_sleep_seconds(double seconds);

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

void platform_condvar_init(platform_condvar_t *condvar);
/* Waits for the condition variable. |timeout_ms| <= 0 waits forever.
   Returns true if signalled, false on timeout/error. */
bool platform_condvar_wait(platform_condvar_t *condvar, platform_mutex_t *mutex, int timeout_ms);
void platform_condvar_signal(platform_condvar_t *condvar);
void platform_condvar_broadcast(platform_condvar_t *condvar);
void platform_condvar_destroy(platform_condvar_t *condvar);

/* -------------------------------------------------------------------------- */
/* Thread scheduling (MMCSS on Windows, no-op on Linux)                       */
/* -------------------------------------------------------------------------- */
/* Registers the current thread with the Multimedia Class Scheduler Service.
   |task_name| is "Video", "Audio", "Capture" or "Games"; unknown names fall
   back to "Video". Boosts the thread to HIGHEST priority (never realtime).
   Returns false when MMCSS is unavailable; the thread is still usable. */
bool platform_thread_begin_mmcss(const char *task_name, platform_mmcss_token *token);
void platform_thread_end_mmcss(platform_mmcss_token *token);

/* Raises process CPU priority to HIGH_PRIORITY_CLASS and disables Windows 11
   EcoQoS / execution-speed power throttling so background recording is not
   starved by games. No-op returning true on Linux. */
bool platform_process_boost_capture_priority(void);

/* Raises the process's WDDM GPU scheduling priority to HIGH (4) via
   gdi32!D3DKMTSetProcessSchedulingPriorityClass -- the same lever OBS uses
   under HAGS so WGC + NVENC do not starve behind a 99% GPU game.
   Must be called after a D3D11 device exists in the process.
   No-op returning true on Linux. */
bool platform_process_set_gpu_priority_high(void);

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
