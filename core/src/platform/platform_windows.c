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
#include <wchar.h>
#include <bcrypt.h>
#include <avrt.h>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "avrt.lib")

/* -------------------------------------------------------------------------- */
/* Timing & Sleep                                                             */
/* -------------------------------------------------------------------------- */
/* A single waitable timer per thread keeps frame pacing accurate without
   calling timeBeginPeriod, which would change the scheduler tick for the
   whole process (and every other application on the system). */
#define SOURIS_CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002UL

typedef struct {
    HANDLE handle;
} timer_slot_t;

static __declspec(thread) timer_slot_t g_thread_timer = { NULL };

static HANDLE platform_thread_waitable_timer(void) {
    if (g_thread_timer.handle)
        return g_thread_timer.handle;

    HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
    typedef HANDLE (WINAPI *create_waitable_timer_ex_fn)(LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD, DWORD);
    create_waitable_timer_ex_fn create_timer_ex = kernel32
        ? (create_waitable_timer_ex_fn)GetProcAddress(kernel32, "CreateWaitableTimerExW")
        : NULL;

    if (create_timer_ex) {
        g_thread_timer.handle = create_timer_ex(NULL, NULL,
            SOURIS_CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    }
    if (!g_thread_timer.handle)
        g_thread_timer.handle = CreateWaitableTimerW(NULL, FALSE, NULL);
    return g_thread_timer.handle;
}

static BOOL CALLBACK platform_qpc_init_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    LARGE_INTEGER *freq = (LARGE_INTEGER*)*ctx;
    if (!QueryPerformanceFrequency(freq))
        return FALSE;
    return TRUE;
}

double platform_clock_get_monotonic_seconds(void) {
    static LARGE_INTEGER freq;
    static INIT_ONCE freq_once = INIT_ONCE_STATIC_INIT;
    LARGE_INTEGER *freq_ptr = &freq;
    InitOnceExecuteOnce(&freq_once, platform_qpc_init_cb, NULL, &freq_ptr);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (freq.QuadPart <= 0)
        return (double)GetTickCount64() / 1000.0;
    return (double)now.QuadPart / (double)freq.QuadPart;
}

void platform_sleep_seconds(double seconds) {
    if (seconds <= 0.0)
        return;

    /* Relative due time is negative, in 100 ns units. Round up so we never
       wake before the requested deadline. */
    LONGLONG due_100ns = (LONGLONG)(seconds * 10000000.0 + 0.999);
    if (due_100ns < 1)
        due_100ns = 1;

    HANDLE timer = platform_thread_waitable_timer();
    if (timer) {
        LARGE_INTEGER due;
        due.QuadPart = -due_100ns;
        if (SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE)) {
            WaitForSingleObject(timer, INFINITE);
            return;
        }
    }

    /* Fallback: Sleep rounds up to the next scheduler tick. */
    DWORD ms = (DWORD)((due_100ns + 9999) / 10000);
    if (ms == 0) ms = 1;
    Sleep(ms);
}

void platform_usleep(uint64_t microseconds) {
    if (microseconds == 0) return;
    platform_sleep_seconds((double)microseconds / 1000000.0);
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
static wchar_t *win32_utf8_to_wide(const char *str) {
    if (!str) return NULL;
    int length = MultiByteToWideChar(CP_UTF8, 0, str, -1, NULL, 0);
    if (length <= 0) return NULL;
    wchar_t *result = (wchar_t*)malloc((size_t)length * sizeof(wchar_t));
    if (!result) return NULL;
    if (MultiByteToWideChar(CP_UTF8, 0, str, -1, result, length) <= 0) {
        free(result);
        return NULL;
    }
    return result;
}

/* Returns a newly allocated \\?\ path when the input is an absolute path that
   is long enough to bypass MAX_PATH. Directory creation on Windows starts
   failing around MAX_PATH - 12 (space reserved for 8.3 names), so switch to
   the extended form before that point. Returns NULL when no prefix is needed. */
static wchar_t *win32_make_extended_path(const wchar_t *path) {
    size_t length = wcslen(path);
    if (length < MAX_PATH - 12 || wcsncmp(path, L"\\\\?\\", 4) == 0)
        return NULL;

    wchar_t *result = NULL;
    if (path[0] == L'\\' && path[1] == L'\\') {
        const wchar_t *rest = path + 2;
        size_t result_length = 8 + wcslen(rest);
        result = (wchar_t*)malloc((result_length + 1) * sizeof(wchar_t));
        if (!result) return NULL;
        wcscpy(result, L"\\\\?\\UNC\\");
        wcscat(result, rest);
    } else if ((path[0] && path[1] == L':') || path[0] == L'\\') {
        size_t result_length = 4 + length;
        result = (wchar_t*)malloc((result_length + 1) * sizeof(wchar_t));
        if (!result) return NULL;
        wcscpy(result, L"\\\\?\\");
        wcscat(result, path);
    }
    return result;
}

static int platform_mkdir_recursive_wide(const wchar_t *path) {
    if (!path || !path[0]) return -1;

    const size_t length = wcslen(path);
    wchar_t *temp = (wchar_t*)malloc((length + 1) * sizeof(wchar_t));
    if (!temp) return -1;
    wcscpy(temp, path);

    for (wchar_t *p = temp; *p; p++) {
        if (*p == L'/') *p = L'\\';
    }

    /* Drop trailing separators, but keep drive roots like "C:\" intact. */
    size_t temp_length = wcslen(temp);
    while (temp_length > 1 && temp[temp_length - 1] == L'\\') {
        if (temp_length == 3 && temp[1] == L':') break;
        temp[--temp_length] = L'\0';
    }

    /* Skip the drive root or the \\server\share prefix. */
    wchar_t *p = temp;
    if (temp_length >= 3 && temp[0] && temp[1] == L':' && temp[2] == L'\\') {
        p = temp + 3;
    } else if (temp_length >= 2 && temp[0] == L'\\' && temp[1] == L'\\') {
        p = temp + 2;
        wchar_t *server_end = wcschr(p, L'\\');
        if (server_end) {
            p = server_end + 1;
            wchar_t *share_end = wcschr(p, L'\\');
            p = share_end ? share_end + 1 : p + wcslen(p);
        } else {
            p += wcslen(p);
        }
    }

    while (*p) {
        if (*p == L'\\') {
            *p = L'\0';
            if (temp[0] && !(wcslen(temp) == 2 && temp[1] == L':')) {
                wchar_t *extended = win32_make_extended_path(temp);
                CreateDirectoryW(extended ? extended : temp, NULL);
                free(extended);
            }
            *p = L'\\';
        }
        p++;
    }

    wchar_t *extended = win32_make_extended_path(temp);
    CreateDirectoryW(extended ? extended : temp, NULL);
    free(extended);

    extended = win32_make_extended_path(temp);
    DWORD attrs = GetFileAttributesW(extended ? extended : temp);
    free(extended);
    free(temp);
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY))
        return 0;
    return -1;
}

int platform_mkdir_recursive(const char *path) {
    if (!path || !path[0]) return -1;
    wchar_t *wide_path = win32_utf8_to_wide(path);
    if (!wide_path) return -1;
    const int result = platform_mkdir_recursive_wide(wide_path);
    free(wide_path);
    return result;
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
    /* Keep a drive root like "C:\" instead of turning it into "C:". */
    if (out_dir[1] == ':' && sep == out_dir + 2) {
        out_dir[3] = '\0';
        return true;
    }
    /* "\\server\share" is the root of a UNC share; it has no usable parent. */
    if (strlen(out_dir) > 2 && out_dir[0] == '\\' && out_dir[1] == '\\') {
        const char *first_sep = strchr(out_dir + 2, '\\');
        if (first_sep == sep && !strchr(sep + 1, '\\'))
            return true;
    }
    *sep = '\0';
    return true;
}

static bool platform_known_folder_child(REFKNOWNFOLDERID folder_id, const wchar_t *child, char *out_path, size_t max_len) {
    PWSTR wide_path = NULL;
    HRESULT hr = SHGetKnownFolderPath(folder_id, 0, NULL, &wide_path);
    bool result = false;
    if (SUCCEEDED(hr) && wide_path) {
        const size_t full_length = wcslen(wide_path) + 1 + wcslen(child);
        wchar_t *full_path = (wchar_t*)malloc((full_length + 1) * sizeof(wchar_t));
        if (full_path) {
            wcscpy(full_path, wide_path);
            wcscat(full_path, L"\\");
            wcscat(full_path, child);
            platform_mkdir_recursive_wide(full_path);

            const int utf8_length = WideCharToMultiByte(CP_UTF8, 0, full_path, -1, NULL, 0, NULL, NULL);
            /* utf8_length includes the terminating NUL; make sure the whole
               string (including NUL) fits in the caller's buffer. */
            if (utf8_length > 0 && (size_t)utf8_length <= max_len) {
                const int written = WideCharToMultiByte(CP_UTF8, 0, full_path, -1, out_path, (int)max_len, NULL, NULL);
                result = written > 0;
            }
            free(full_path);
        }
        CoTaskMemFree(wide_path);
    }
    return result;
}

bool platform_get_user_videos_dir(char *out_path, size_t max_len) {
    if (!out_path || max_len == 0) return false;
    if (platform_known_folder_child(&FOLDERID_Videos, L"SourisGSR", out_path, max_len))
        return true;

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
    if (platform_known_folder_child(&FOLDERID_RoamingAppData, L"sourisgsr", out_path, max_len))
        return true;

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

void platform_condvar_init(platform_condvar_t *condvar) {
    if (condvar) InitializeConditionVariable(condvar);
}

bool platform_condvar_wait(platform_condvar_t *condvar, platform_mutex_t *mutex, int timeout_ms) {
    if (!condvar || !mutex) return false;
    if (timeout_ms <= 0) {
        return SleepConditionVariableCS(condvar, mutex, INFINITE) != 0;
    }
    return SleepConditionVariableCS(condvar, mutex, (DWORD)timeout_ms) != 0;
}

void platform_condvar_signal(platform_condvar_t *condvar) {
    if (condvar) WakeConditionVariable(condvar);
}

void platform_condvar_broadcast(platform_condvar_t *condvar) {
    if (condvar) WakeAllConditionVariable(condvar);
}

void platform_condvar_destroy(platform_condvar_t *condvar) {
    (void)condvar;
}

/* -------------------------------------------------------------------------- */
/* Thread scheduling (MMCSS)                                                  */
/* -------------------------------------------------------------------------- */
bool platform_thread_begin_mmcss(const char *task_name, platform_mmcss_token *token) {
    if (token) *token = NULL;

    /* Never use REALTIME_PRIORITY_CLASS / THREAD_PRIORITY_TIME_CRITICAL:
       starving the desktop compositor causes dropped frames and input lag. */
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

    WCHAR wide_name[32];
    const char *name = task_name ? task_name : "Video";
    if (strcmp(name, "Audio") == 0)
        name = "Audio";
    else if (strcmp(name, "Capture") == 0)
        name = "Capture";
    else if (strcmp(name, "Games") == 0)
        name = "Games";
    else
        name = "Video";
    MultiByteToWideChar(CP_UTF8, 0, name, -1, wide_name, (int)(sizeof(wide_name) / sizeof(wide_name[0])));

    DWORD task_index = 0;
    HANDLE handle = AvSetMmThreadCharacteristicsW(wide_name, &task_index);
    if (!handle)
        return false;

    AvSetMmThreadPriority(handle, AVRT_PRIORITY_HIGH);
    if (token)
        *token = handle;
    return true;
}

void platform_thread_end_mmcss(platform_mmcss_token *token) {
    if (!token || !*token)
        return;
    AvRevertMmThreadCharacteristics(*token);
    *token = NULL;
}

bool platform_process_boost_capture_priority(void) {
    /* High CPU priority (games run at HIGH; ABOVE_NORMAL loses CPU under
       heavy game load; never REALTIME_PRIORITY_CLASS). */
    const BOOL prio_ok = SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);

    /* Disable Windows 11 EcoQoS / background execution-speed throttling so a
       windowless recorder process does not get parked on efficiency cores. */
#ifdef PROCESS_POWER_THROTTLING_CURRENT_VERSION
    PROCESS_POWER_THROTTLING_STATE state;
    ZeroMemory(&state, sizeof(state));
    state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    state.StateMask = 0;
    (void)SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state));
#endif

    return prio_ok != FALSE;
}

bool platform_process_set_gpu_priority_high(void) {
    typedef LONG (WINAPI *pfn_D3DKMTSetProcessSchedulingPriorityClass)(HANDLE, int);
    HMODULE loaded = NULL;
    HMODULE gdi32 = GetModuleHandleW(L"gdi32.dll");
    if (!gdi32) {
        loaded = LoadLibraryExW(L"gdi32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        gdi32 = loaded;
    }
    if (!gdi32)
        return false;

    pfn_D3DKMTSetProcessSchedulingPriorityClass set_gpu_prio =
        (pfn_D3DKMTSetProcessSchedulingPriorityClass)GetProcAddress(
            gdi32, "D3DKMTSetProcessSchedulingPriorityClass");
    LONG status = -1;
    if (set_gpu_prio) {
        /* 4 = D3DKMT_SCHEDULINGPRIORITYCLASS_HIGH */
        status = set_gpu_prio(GetCurrentProcess(), 4);
    }
    if (loaded)
        FreeLibrary(loaded);
    return status == 0;
}

/* -------------------------------------------------------------------------- */
/* Console & Process Signals                                                  */
/* -------------------------------------------------------------------------- */
static platform_ctrl_handler_t g_ctrl_handler = NULL;
static INIT_ONCE g_ctrl_once = INIT_ONCE_STATIC_INIT;

static BOOL WINAPI console_ctrl_handler(DWORD ctrl_type) {
    platform_ctrl_handler_t handler = (platform_ctrl_handler_t)g_ctrl_handler;
    switch (ctrl_type) {
        case CTRL_C_EVENT:
        case CTRL_BREAK_EVENT:
        case CTRL_CLOSE_EVENT:
            if (handler) {
                handler();
                return TRUE;
            }
            break;
        default:
            break;
    }
    return FALSE;
}

static BOOL CALLBACK ctrl_register_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    return SetConsoleCtrlHandler(console_ctrl_handler, TRUE);
}

void platform_set_ctrl_c_handler(platform_ctrl_handler_t handler) {
    /* Register the process handler exactly once; the callback pointer itself is
       a single aligned store, so concurrent setters cannot race the handler. */
    InitOnceExecuteOnce(&g_ctrl_once, ctrl_register_cb, NULL, NULL);
    InterlockedExchangePointer((PVOID volatile*)&g_ctrl_handler, (PVOID)handler);
}

/* -------------------------------------------------------------------------- */
/* Local IPC Sockets (AF_UNIX)                                                */
/* -------------------------------------------------------------------------- */
static SRWLOCK g_wsa_lock = SRWLOCK_INIT;
static int g_wsa_refcount = 0;

bool platform_ipc_init(void) {
    bool ok = true;
    AcquireSRWLockExclusive(&g_wsa_lock);
    if (g_wsa_refcount == 0) {
        WSADATA wsa;
        ok = WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    }
    if (ok)
        ++g_wsa_refcount;
    ReleaseSRWLockExclusive(&g_wsa_lock);
    return ok;
}

void platform_ipc_cleanup(void) {
    AcquireSRWLockExclusive(&g_wsa_lock);
    if (g_wsa_refcount > 0) {
        --g_wsa_refcount;
        if (g_wsa_refcount == 0)
            WSACleanup();
    }
    ReleaseSRWLockExclusive(&g_wsa_lock);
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
