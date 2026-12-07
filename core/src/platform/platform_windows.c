#define _CRT_RAND_S
#define _CRT_SECURE_NO_WARNINGS

#include "../../include/platform/platform.h"

#if defined(SOURIS_OS_WINDOWS)

#include <windows.h>
#include <winsock2.h>
#include <afunix.h>
#include <shlobj.h>
#include <mmsystem.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stddef.h>
#include <bcrypt.h>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "winmm.lib")

/* -------------------------------------------------------------------------- */
/* Timing & Sleep                                                             */
/* -------------------------------------------------------------------------- */
/* Ask Windows for 1ms timer resolution once; otherwise Sleep(1) and the
   recorder frame pacing round up to the default 15.6ms scheduler tick. */
static void platform_timer_cleanup(void) {
    timeEndPeriod(1);
}

static BOOL CALLBACK platform_timer_init_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    timeBeginPeriod(1);
    atexit(platform_timer_cleanup);
    return TRUE;
}

static void platform_enable_high_resolution_timer(void) {
    static INIT_ONCE timer_once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce(&timer_once, platform_timer_init_cb, NULL, NULL);
}

double platform_clock_get_monotonic_seconds(void) {
    static LARGE_INTEGER freq;
    static int initialized = 0;
    if (!initialized) {
        QueryPerformanceFrequency(&freq);
        initialized = 1;
    }
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart / (double)freq.QuadPart;
}

void platform_usleep(uint64_t microseconds) {
    if (microseconds == 0) return;
    platform_enable_high_resolution_timer();
    DWORD ms = (DWORD)(microseconds / 1000);
    if (ms == 0) ms = 1; /* Best effort minimum resolution */
    Sleep(ms);
}

/* -------------------------------------------------------------------------- */
/* Random Numbers                                                             */
/* -------------------------------------------------------------------------- */
bool platform_get_random_characters(char *buffer, int buffer_size, const char *alphabet, size_t alphabet_size) {
    if (!buffer || buffer_size <= 0 || !alphabet || alphabet_size == 0)
        return false;

    NTSTATUS status = BCryptGenRandom(NULL, (PUCHAR)buffer, (ULONG)buffer_size, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (!BCRYPT_SUCCESS(status)) {
        /* Fallback with rand_s if BCrypt fails */
        for (int i = 0; i < buffer_size; ++i) {
            unsigned int val = 0;
            if (rand_s(&val) != 0) val = (unsigned int)rand();
            buffer[i] = alphabet[val % alphabet_size];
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
    char temp[MAX_PATH];
    strncpy(temp, path, sizeof(temp) - 1);
    temp[sizeof(temp) - 1] = '\0';

    for (char *p = temp; *p; p++) {
        if (*p == '/') *p = '\\';
    }

    /* Skip drive letter or leading root prefix e.g. "C:\" */
    char *p = temp;
    if (temp[1] == ':' && temp[2] == '\\') {
        p = temp + 3;
    } else if (temp[0] == '\\' && temp[1] == '\\') {
        p = temp + 2;
    }

    while (*p) {
        if (*p == '\\') {
            *p = '\0';
            if (temp[0] && !(temp[1] == ':' && temp[2] == '\0')) {
                CreateDirectoryA(temp, NULL);
            }
            *p = '\\';
        }
        p++;
    }
    CreateDirectoryA(temp, NULL);

    DWORD attrs = GetFileAttributesA(temp);
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY))
        return 0;
    return -1;
}

bool platform_dirname(const char *path, char *out_dir, size_t max_len) {
    if (!path || !out_dir || max_len == 0) return false;
    strncpy(out_dir, path, max_len - 1);
    out_dir[max_len - 1] = '\0';

    char *last_slash = strrchr(out_dir, '/');
    char *last_backslash = strrchr(out_dir, '\\');
    char *sep = (last_slash > last_backslash) ? last_slash : last_backslash;

    if (!sep) {
        strncpy(out_dir, ".", max_len);
        return true;
    }
    if (sep == out_dir) {
        out_dir[1] = '\0';
        return true;
    }
    *sep = '\0';
    return true;
}

bool platform_get_user_videos_dir(char *out_path, size_t max_len) {
    if (!out_path || max_len == 0) return false;
    PWSTR wpath = NULL;
    HRESULT hr = SHGetKnownFolderPath(&FOLDERID_Videos, 0, NULL, &wpath);
    if (SUCCEEDED(hr) && wpath) {
        int n = WideCharToMultiByte(CP_UTF8, 0, wpath, -1, out_path, (int)max_len, NULL, NULL);
        CoTaskMemFree(wpath);
        if (n > 0) {
            strncat(out_path, "\\SourisGSR", max_len - strlen(out_path) - 1);
            platform_mkdir_recursive(out_path);
            return true;
        }
    }
    const char *userprofile = getenv("USERPROFILE");
    if (userprofile) {
        snprintf(out_path, max_len, "%s\\Videos\\SourisGSR", userprofile);
        platform_mkdir_recursive(out_path);
        return true;
    }
    return false;
}

bool platform_get_user_config_dir(char *out_path, size_t max_len) {
    if (!out_path || max_len == 0) return false;
    PWSTR wpath = NULL;
    HRESULT hr = SHGetKnownFolderPath(&FOLDERID_RoamingAppData, 0, NULL, &wpath);
    if (SUCCEEDED(hr) && wpath) {
        int n = WideCharToMultiByte(CP_UTF8, 0, wpath, -1, out_path, (int)max_len, NULL, NULL);
        CoTaskMemFree(wpath);
        if (n > 0) {
            strncat(out_path, "\\sourisgsr", max_len - strlen(out_path) - 1);
            platform_mkdir_recursive(out_path);
            return true;
        }
    }
    const char *appdata = getenv("APPDATA");
    if (appdata) {
        snprintf(out_path, max_len, "%s\\sourisgsr", appdata);
        platform_mkdir_recursive(out_path);
        return true;
    }
    return false;
}

/* -------------------------------------------------------------------------- */
/* Dynamic Library Loading                                                    */
/* -------------------------------------------------------------------------- */
void* platform_dlopen(const char *filename) {
    if (!filename) return NULL;
    int wlen = MultiByteToWideChar(CP_UTF8, 0, filename, -1, NULL, 0);
    if (wlen <= 0) return NULL;
    wchar_t *wfile = (wchar_t*)malloc(wlen * sizeof(wchar_t));
    if (!wfile) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, filename, -1, wfile, wlen);
    HMODULE mod = LoadLibraryW(wfile);
    free(wfile);
    return (void*)mod;
}

void* platform_dlsym(void *handle, const char *symbol) {
    if (!handle || !symbol) return NULL;
    return (void*)GetProcAddress((HMODULE)handle, symbol);
}

void platform_dlclose(void *handle) {
    if (handle) {
        FreeLibrary((HMODULE)handle);
    }
}

/* -------------------------------------------------------------------------- */
/* Threads & Synchronization                                                  */
/* -------------------------------------------------------------------------- */
typedef struct {
    platform_thread_func func;
    void *arg;
    void *retval;
} thread_wrapper_t;

static DWORD WINAPI win32_thread_proc(LPVOID lpParam) {
    thread_wrapper_t *w = (thread_wrapper_t*)lpParam;
    platform_thread_func func = w->func;
    void *arg = w->arg;
    free(w);
    func(arg);
    return 0;
}

bool platform_thread_create(platform_thread_t *thread, platform_thread_func func, void *arg) {
    if (!thread || !func) return false;
    thread_wrapper_t *w = (thread_wrapper_t*)malloc(sizeof(thread_wrapper_t));
    if (!w) return false;
    w->func = func;
    w->arg = arg;
    w->retval = NULL;

    HANDLE h = CreateThread(NULL, 0, win32_thread_proc, w, 0, NULL);
    if (!h) {
        free(w);
        return false;
    }
    *thread = h;
    return true;
}

bool platform_thread_join(platform_thread_t thread, void **retval) {
    if (!thread || thread == INVALID_HANDLE_VALUE) return false;
    DWORD wait_res = WaitForSingleObject(thread, INFINITE);
    if (wait_res != WAIT_OBJECT_0) {
        CloseHandle(thread);
        return false;
    }
    CloseHandle(thread);
    if (retval) *retval = NULL;
    return true;
}

void platform_mutex_init(platform_mutex_t *mutex) {
    if (mutex) InitializeCriticalSection(mutex);
}

void platform_mutex_lock(platform_mutex_t *mutex) {
    if (mutex) EnterCriticalSection(mutex);
}

void platform_mutex_unlock(platform_mutex_t *mutex) {
    if (mutex) LeaveCriticalSection(mutex);
}

void platform_mutex_destroy(platform_mutex_t *mutex) {
    if (mutex) DeleteCriticalSection(mutex);
}

/* -------------------------------------------------------------------------- */
/* Console & Process Signals                                                  */
/* -------------------------------------------------------------------------- */
static platform_ctrl_handler_t g_ctrl_handler = NULL;

static BOOL WINAPI console_ctrl_handler(DWORD ctrl_type) {
    switch (ctrl_type) {
        case CTRL_C_EVENT:
        case CTRL_BREAK_EVENT:
        case CTRL_CLOSE_EVENT:
            if (g_ctrl_handler) {
                g_ctrl_handler();
                return TRUE;
            }
            break;
        default:
            break;
    }
    return FALSE;
}

void platform_set_ctrl_c_handler(platform_ctrl_handler_t handler) {
    g_ctrl_handler = handler;
    if (handler) {
        SetConsoleCtrlHandler(console_ctrl_handler, TRUE);
    } else {
        SetConsoleCtrlHandler(console_ctrl_handler, FALSE);
    }
}

/* -------------------------------------------------------------------------- */
/* Local IPC Sockets (AF_UNIX)                                                */
/* -------------------------------------------------------------------------- */
static int g_wsa_initialized = 0;

bool platform_ipc_init(void) {
    if (!g_wsa_initialized) {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
        g_wsa_initialized = 1;
    }
    return true;
}

void platform_ipc_cleanup(void) {
    if (g_wsa_initialized) {
        WSACleanup();
        g_wsa_initialized = 0;
    }
}

platform_socket_t platform_ipc_server_create(const char *socket_path) {
    if (!socket_path || !platform_ipc_init()) return SOURIS_INVALID_SOCKET;
    DeleteFileA(socket_path);

    SOCKET s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) {
        return SOURIS_INVALID_SOCKET;
    }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, socket_path, sizeof(addr.sun_path) - 1);
    int addr_len = (int)(offsetof(struct sockaddr_un, sun_path) + strlen(addr.sun_path) + 1);

    if (bind(s, (struct sockaddr*)&addr, addr_len) == SOCKET_ERROR) {
        closesocket(s);
        return SOURIS_INVALID_SOCKET;
    }

    if (listen(s, 5) == SOCKET_ERROR) {
        closesocket(s);
        DeleteFileA(socket_path);
        return SOURIS_INVALID_SOCKET;
    }

    return (platform_socket_t)s;
}

platform_socket_t platform_ipc_server_accept(platform_socket_t server_sock) {
    if (server_sock == SOURIS_INVALID_SOCKET) return SOURIS_INVALID_SOCKET;
    fd_set readfds;
    FD_ZERO(&readfds);
    FD_SET((SOCKET)server_sock, &readfds);
    struct timeval tv;
    tv.tv_sec = 5;
    tv.tv_usec = 0;
    int sel = select(0, &readfds, NULL, NULL, &tv);
    if (sel <= 0) return SOURIS_INVALID_SOCKET;

    SOCKET s = accept((SOCKET)server_sock, NULL, NULL);
    if (s == INVALID_SOCKET) return SOURIS_INVALID_SOCKET;
    DWORD rcv_timeout_ms = 5000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&rcv_timeout_ms, sizeof(rcv_timeout_ms));
    return (platform_socket_t)s;
}

platform_socket_t platform_ipc_client_connect(const char *socket_path) {
    if (!socket_path || !platform_ipc_init()) return SOURIS_INVALID_SOCKET;

    SOCKET s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) return SOURIS_INVALID_SOCKET;

    DWORD rcv_timeout_ms = 5000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&rcv_timeout_ms, sizeof(rcv_timeout_ms));

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, socket_path, sizeof(addr.sun_path) - 1);
    int addr_len = (int)(offsetof(struct sockaddr_un, sun_path) + strlen(addr.sun_path) + 1);

    if (connect(s, (struct sockaddr*)&addr, addr_len) == SOCKET_ERROR) {
        closesocket(s);
        return SOURIS_INVALID_SOCKET;
    }

    return (platform_socket_t)s;
}

int platform_ipc_send(platform_socket_t sock, const void *buf, size_t len) {
    if (sock == SOURIS_INVALID_SOCKET || !buf) return -1;
    return send((SOCKET)sock, (const char*)buf, (int)len, 0);
}

int platform_ipc_recv(platform_socket_t sock, void *buf, size_t len) {
    if (sock == SOURIS_INVALID_SOCKET || !buf) return -1;
    return recv((SOCKET)sock, (char*)buf, (int)len, 0);
}

void platform_ipc_close(platform_socket_t sock) {
    if (sock != SOURIS_INVALID_SOCKET) {
        closesocket((SOCKET)sock);
    }
}

void platform_ipc_unlink(const char *socket_path) {
    if (socket_path) {
        DeleteFileA(socket_path);
    }
}

#endif /* SOURIS_OS_WINDOWS */
