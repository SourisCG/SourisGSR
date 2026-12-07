#pragma once

/*
    Small Win32/POSIX compatibility layer used by the full overlay UI when it
    is built for Windows. It is intentionally header-only so every translation
    unit can include it without adding another link dependency.

    It must be included before any Windows header that could pull in
    winsock.h (the old one), because we need winsock2.h for AF_UNIX.
*/

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <afunix.h>
#include <windows.h>
#ifdef ERROR
#undef ERROR
#endif
#ifdef DELETE
#undef DELETE
#endif

#include <io.h>
#include <direct.h>
#include <process.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <BaseTsd.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#if defined(_MSC_VER) && !defined(_SSIZE_T_DEFINED)
typedef SSIZE_T ssize_t;
#define _SSIZE_T_DEFINED
#endif
#if defined(_MSC_VER) && !defined(_PID_T_DEFINED)
typedef intptr_t pid_t;
#define _PID_T_DEFINED
#endif

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#ifndef S_ISDIR
#define S_ISDIR(m) (((m) & _S_IFMT) == _S_IFDIR)
#endif
#ifndef S_ISREG
#define S_ISREG(m) (((m) & _S_IFMT) == _S_IFREG)
#endif

#ifndef F_OK
#define F_OK 0
#endif
#ifndef W_OK
#define W_OK 2
#endif
#ifndef R_OK
#define R_OK 4
#endif

#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
#ifndef O_NONBLOCK
#define O_NONBLOCK 0
#endif
#ifndef O_RDONLY
#define O_RDONLY _O_RDONLY
#endif
#ifndef O_WRONLY
#define O_WRONLY _O_WRONLY
#endif
#ifndef O_RDWR
#define O_RDWR _O_RDWR
#endif
#ifndef O_CREAT
#define O_CREAT _O_CREAT
#endif
#ifndef O_APPEND
#define O_APPEND _O_APPEND
#endif
#ifndef O_BINARY
#define O_BINARY _O_BINARY
#endif
#ifndef O_TRUNC
#define O_TRUNC _O_TRUNC
#endif

#ifndef EWOULDBLOCK
#define EWOULDBLOCK WSAEWOULDBLOCK
#endif
#ifndef EINPROGRESS
#define EINPROGRESS WSAEINPROGRESS
#endif
#ifndef ECONNREFUSED
#define ECONNREFUSED WSAECONNREFUSED
#endif
#ifndef ENOENT
#define ENOENT 2
#endif
#ifndef EEXIST
#define EEXIST 17
#endif
#ifndef EINTR
#define EINTR 4
#endif

/* POSIX file API -> UCRT names (avoid defining open/read/write/close which collide with C++ methods). */
#define unlink _unlink
#define access _access
#define lseek _lseek
#define fdopen _fdopen
#define fileno _fileno
#define strdup _strdup
#define getpid _getpid
#define fsync _commit
#define ftruncate _chsize_s
#define strcasecmp _stricmp
#define strncasecmp _strnicmp

#define mkdir(path, mode) _mkdir(path)
#define rmdir(path) _rmdir(path)
#define getcwd(buffer, size) _getcwd((buffer), (int)(size))

static inline int usleep(unsigned int microseconds) {
    Sleep((DWORD)(microseconds / 1000u));
    return 0;
}

static inline struct tm *localtime_r(const time_t *time_value, struct tm *result) {
    if(localtime_s(result, time_value) != 0)
        return nullptr;
    return result;
}

static inline struct tm *gmtime_r(const time_t *time_value, struct tm *result) {
    if(gmtime_s(result, time_value) != 0)
        return nullptr;
    return result;
}

static inline int setenv(const char *name, const char *value, int overwrite) {
    if(!overwrite) {
        char existing[2];
        if(GetEnvironmentVariableA(name, existing, sizeof(existing)) != 0)
            return 0;
    }
    return _putenv_s(name, value);
}

static inline int unsetenv(const char *name) {
    return _putenv_s(name, "");
}

#endif /* _WIN32 */
