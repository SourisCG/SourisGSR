#include "../../include/cli/ipc.h"
#include "../../include/recorder/error.h"
#include "../../include/recorder/replay_save.h"
#include "../../include/json.h"
#include "../../include/log.h"

#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <afunix.h>
#include <windows.h>
#include "../../include/platform/platform.h"
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#if defined(_MSC_VER)
#include <BaseTsd.h>
typedef SSIZE_T ssize_t;
#endif
#define ipc_close_fd(fd) closesocket((SOCKET)(fd))
#define ipc_sock_errno() WSAGetLastError()
#define ipc_is_eintr() (WSAGetLastError() == WSAEINTR)
#define ipc_is_wouldblock() (WSAGetLastError() == WSAEWOULDBLOCK)
#define ipc_mutex_init(m) (platform_mutex_init(m), 0)
#define ipc_mutex_lock(m) platform_mutex_lock(m)
#define ipc_mutex_unlock(m) platform_mutex_unlock(m)
#define ipc_mutex_destroy(m) platform_mutex_destroy(m)
#else
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>

#ifdef __linux__
#include <sys/epoll.h>
#else
#include <sys/event.h>
#include <sys/time.h>
#endif
#define ipc_close_fd(fd) close(fd)
#define ipc_sock_errno() errno
#define ipc_is_eintr() (errno == EINTR)
#define ipc_is_wouldblock() (errno == EAGAIN || errno == EWOULDBLOCK)
#define ipc_mutex_init(m) pthread_mutex_init((m), NULL)
#define ipc_mutex_lock(m) pthread_mutex_lock(m)
#define ipc_mutex_unlock(m) pthread_mutex_unlock(m)
#define ipc_mutex_destroy(m) pthread_mutex_destroy(m)
#endif

#define GSR_IPC_MAX_REQUEST_NAME_SIZE 64
#define GSR_IPC_MAX_EVENTS (2 + GSR_IPC_MAX_CLIENTS*2)
#define GSR_IPC_SHUTDOWN_SEND_TIMEOUT_MILLISECONDS 1000
#define GSR_IPC_SOCKET_MODE 0600

#define GSR_IPC_WAKEUP_QUIT (1 << 0)
#define GSR_IPC_WAKEUP_COMPLETED_REQUEST (1 << 1)

typedef struct {
    int64_t id;
    char name[GSR_IPC_MAX_REQUEST_NAME_SIZE];
    sj_Value data;
    bool has_data;
    const char *request_end;
} gsr_ipc_request;

#ifdef _WIN32
typedef gsr_ipc_socket_t gsr_ipc_fd_t;
#define GSR_IPC_INVALID_FD GSR_IPC_SOCKET_INVALID
static inline gsr_ipc_fd_t ipc_fd_from_int(gsr_ipc_socket_t fd) {
    return fd;
}
#else
typedef gsr_ipc_socket_t gsr_ipc_fd_t;
#define GSR_IPC_INVALID_FD GSR_IPC_SOCKET_INVALID
static inline gsr_ipc_fd_t ipc_fd_from_int(gsr_ipc_socket_t fd) {
    return fd;
}
#endif

typedef struct {
    gsr_ipc_fd_t fd;
    bool readable;
    bool writable;
    bool error;
} gsr_ipc_event;

static bool string_is_only_whitespace(const char *str, size_t size) {
    for(size_t i = 0; i < size; ++i) {
        if(str[i] != ' ' && str[i] != '\t' && str[i] != '\r' && str[i] != '\n')
            return false;
    }
    return true;
}

static bool fd_set_cloexec(gsr_ipc_fd_t fd) {
#ifdef _WIN32
    (void)fd;
    return true;
#else
    const int flags = fcntl(fd, F_GETFD);
    return flags != -1 && fcntl(fd, F_SETFD, flags | FD_CLOEXEC) != -1;
#endif
}

static bool fd_set_nonblocking(gsr_ipc_fd_t fd) {
#ifdef _WIN32
    u_long mode = 1;
    return ioctlsocket(fd, FIONBIO, &mode) == 0;
#else
    const int flags = fcntl(fd, F_GETFL);
    return flags != -1 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) != -1;
#endif
}

#if defined(_WIN32)
#define GSR_WIN_MAX_POLLERS 64

typedef struct {
    WSAPOLLFD fds[GSR_IPC_MAX_EVENTS];
    int num_fds;
} gsr_win_poller;

static gsr_win_poller *g_win_pollers[GSR_WIN_MAX_POLLERS];
static CRITICAL_SECTION g_win_pollers_lock;
static INIT_ONCE g_win_pollers_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK win_pollers_init_lock_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    InitializeCriticalSection(&g_win_pollers_lock);
    return TRUE;
}

static gsr_win_poller* ipc_win_poller_get(const gsr_ipc *self) {
    if(self->poll_fd < 0 || self->poll_fd >= GSR_WIN_MAX_POLLERS)
        return NULL;
    return g_win_pollers[self->poll_fd];
}

static bool ipc_poller_init(gsr_ipc *self) {
    InitOnceExecuteOnce(&g_win_pollers_once, win_pollers_init_lock_cb, NULL, NULL);
    gsr_win_poller *poller = (gsr_win_poller*)calloc(1, sizeof(gsr_win_poller));
    if(!poller)
        return false;

    EnterCriticalSection(&g_win_pollers_lock);
    int slot = -1;
    for(int i = 0; i < GSR_WIN_MAX_POLLERS; ++i) {
        if(!g_win_pollers[i]) {
            g_win_pollers[i] = poller;
            slot = i;
            break;
        }
    }
    LeaveCriticalSection(&g_win_pollers_lock);

    if(slot == -1) {
        free(poller);
        return false;
    }
    self->poll_fd = slot;
    return true;
}

static void ipc_poller_deinit(gsr_ipc *self) {
    if(self->poll_fd < 0 || self->poll_fd >= GSR_WIN_MAX_POLLERS)
        return;
    InitOnceExecuteOnce(&g_win_pollers_once, win_pollers_init_lock_cb, NULL, NULL);
    EnterCriticalSection(&g_win_pollers_lock);
    gsr_win_poller *poller = g_win_pollers[self->poll_fd];
    g_win_pollers[self->poll_fd] = NULL;
    LeaveCriticalSection(&g_win_pollers_lock);
    free(poller);
    self->poll_fd = -1;
}

static bool ipc_poller_add(gsr_ipc *self, gsr_ipc_fd_t fd) {
    gsr_win_poller *poller = ipc_win_poller_get(self);
    if(!poller || poller->num_fds >= GSR_IPC_MAX_EVENTS)
        return false;
    poller->fds[poller->num_fds].fd = fd;
    poller->fds[poller->num_fds].events = POLLRDNORM;
    poller->fds[poller->num_fds].revents = 0;
    ++poller->num_fds;
    return true;
}

static bool ipc_poller_set_write_notify(gsr_ipc *self, gsr_ipc_fd_t fd, bool enable) {
    gsr_win_poller *poller = ipc_win_poller_get(self);
    if(!poller)
        return false;
    for(int i = 0; i < poller->num_fds; ++i) {
        if(poller->fds[i].fd == fd) {
            if(enable)
                poller->fds[i].events |= POLLWRNORM;
            else
                poller->fds[i].events &= ~POLLWRNORM;
            return true;
        }
    }
    return false;
}

static void ipc_poller_remove(gsr_ipc *self, gsr_ipc_fd_t fd) {
    gsr_win_poller *poller = ipc_win_poller_get(self);
    if(!poller)
        return;
    for(int i = 0; i < poller->num_fds; ++i) {
        if(poller->fds[i].fd == fd) {
            for(int j = i; j < poller->num_fds - 1; ++j)
                poller->fds[j] = poller->fds[j + 1];
            --poller->num_fds;
            return;
        }
    }
}

static int ipc_poller_wait(gsr_ipc *self, gsr_ipc_event *events, int events_capacity) {
    gsr_win_poller *poller = ipc_win_poller_get(self);
    if(!poller || poller->num_fds <= 0)
        return -1;
    const int ready = WSAPoll(poller->fds, (ULONG)poller->num_fds, -1);
    if(ready == SOCKET_ERROR)
        return ipc_is_eintr() ? 0 : -1;

    int out = 0;
    for(int i = 0; i < poller->num_fds && out < events_capacity; ++i) {
        const short revents = poller->fds[i].revents;
        if(revents == 0)
            continue;
        events[out].fd = poller->fds[i].fd;
        events[out].readable = (revents & (POLLRDNORM | POLLHUP)) != 0;
        events[out].writable = (revents & POLLWRNORM) != 0;
        events[out].error = (revents & (POLLERR | POLLNVAL)) != 0 ||
                            ((revents & POLLHUP) != 0 && (revents & POLLRDNORM) == 0);
        ++out;
    }
    return out;
}

static int ipc_create_wakeup_pair(gsr_ipc_socket_t sv[2]) {
    SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if(listener == INVALID_SOCKET)
        return -1;

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;

    if(bind(listener, (struct sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR ||
       listen(listener, 1) == SOCKET_ERROR) {
        closesocket(listener);
        return -1;
    }

    int addrlen = sizeof(addr);
    if(getsockname(listener, (struct sockaddr*)&addr, &addrlen) == SOCKET_ERROR) {
        closesocket(listener);
        return -1;
    }

    SOCKET client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if(client == INVALID_SOCKET) {
        closesocket(listener);
        return -1;
    }

    if(connect(client, (struct sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR) {
        closesocket(client);
        closesocket(listener);
        return -1;
    }

    SOCKET server = accept(listener, NULL, NULL);
    closesocket(listener);
    if(server == INVALID_SOCKET) {
        closesocket(client);
        return -1;
    }

    sv[0] = (gsr_ipc_socket_t)server;
    sv[1] = (gsr_ipc_socket_t)client;
    return 0;
}
#elif defined(__linux__)
static bool ipc_poller_init(gsr_ipc *self) {
    self->poll_fd = epoll_create1(EPOLL_CLOEXEC);
    if(self->poll_fd == -1) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_ipc: failed to create an epoll instance, error: %s", strerror(errno));
        return false;
    }
    return true;
}

static bool ipc_poller_add(gsr_ipc *self, int fd) {
    struct epoll_event event;
    memset(&event, 0, sizeof(event));
    event.events = EPOLLIN | EPOLLET;
    event.data.fd = fd;
    return epoll_ctl(self->poll_fd, EPOLL_CTL_ADD, fd, &event) == 0;
}

static bool ipc_poller_set_write_notify(gsr_ipc *self, int fd, bool enable) {
    struct epoll_event event;
    memset(&event, 0, sizeof(event));
    event.events = EPOLLIN | EPOLLET | (enable ? EPOLLOUT : 0);
    event.data.fd = fd;
    return epoll_ctl(self->poll_fd, EPOLL_CTL_MOD, fd, &event) == 0;
}

/* Returns the number of events, or -1 on failure. Waits until at least one event is available */
static int ipc_poller_wait(gsr_ipc *self, gsr_ipc_event *events, int events_capacity) {
    struct epoll_event platform_events[GSR_IPC_MAX_EVENTS];
    if(events_capacity > GSR_IPC_MAX_EVENTS)
        events_capacity = GSR_IPC_MAX_EVENTS;

    const int num_events = epoll_wait(self->poll_fd, platform_events, events_capacity, -1);
    if(num_events == -1)
        return errno == EINTR ? 0 : -1;

    for(int i = 0; i < num_events; ++i) {
        events[i].fd = platform_events[i].data.fd;
        events[i].readable = platform_events[i].events & (EPOLLIN | EPOLLHUP | EPOLLERR);
        events[i].writable = platform_events[i].events & EPOLLOUT;
        events[i].error = false;
    }
    return num_events;
}
#else
static bool ipc_poller_init(gsr_ipc *self) {
    self->poll_fd = kqueue();
    if(self->poll_fd == -1) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_ipc: failed to create a kqueue instance, error: %s", strerror(errno));
        return false;
    }
    fd_set_cloexec(self->poll_fd);
    return true;
}

static bool ipc_poller_add(gsr_ipc *self, int fd) {
    struct kevent change;
    EV_SET(&change, fd, EVFILT_READ, EV_ADD | EV_CLEAR, 0, 0, NULL);
    return kevent(self->poll_fd, &change, 1, NULL, 0, NULL) != -1;
}

static bool ipc_poller_set_write_notify(gsr_ipc *self, int fd, bool enable) {
    struct kevent change;
    EV_SET(&change, fd, EVFILT_WRITE, enable ? (EV_ADD | EV_CLEAR) : EV_DELETE, 0, 0, NULL);
    return kevent(self->poll_fd, &change, 1, NULL, 0, NULL) != -1;
}

/* Returns the number of events, or -1 on failure. Waits until at least one event is available */
static int ipc_poller_wait(gsr_ipc *self, gsr_ipc_event *events, int events_capacity) {
    struct kevent platform_events[GSR_IPC_MAX_EVENTS];
    if(events_capacity > GSR_IPC_MAX_EVENTS)
        events_capacity = GSR_IPC_MAX_EVENTS;

    const int num_events = kevent(self->poll_fd, NULL, 0, platform_events, events_capacity, NULL);
    if(num_events == -1)
        return errno == EINTR ? 0 : -1;

    for(int i = 0; i < num_events; ++i) {
        events[i].fd = platform_events[i].ident;
        events[i].readable = platform_events[i].filter == EVFILT_READ;
        events[i].writable = platform_events[i].filter == EVFILT_WRITE;
        events[i].error = false;
    }
    return num_events;
}
#endif

/* Only used when the ipc thread exits, to not lose replies that haven't been fully sent yet */
static bool ipc_send_all_blocking(gsr_ipc_fd_t fd, const char *data, size_t size) {
    size_t offset = 0;
    while(offset < size) {
        const ssize_t bytes_written = send(fd, data + offset, (int)(size - offset), MSG_NOSIGNAL);
        if(bytes_written > 0) {
            offset += (size_t)bytes_written;
            continue;
        }

        if(bytes_written == -1 && ipc_is_eintr())
            continue;

        if(bytes_written == -1 && ipc_is_wouldblock()) {
#ifdef _WIN32
            WSAPOLLFD poll_fd;
            poll_fd.fd = fd;
            poll_fd.events = POLLWRNORM;
            poll_fd.revents = 0;
            const int poll_result = WSAPoll(&poll_fd, 1, GSR_IPC_SHUTDOWN_SEND_TIMEOUT_MILLISECONDS);
#else
            struct pollfd poll_fd;
            poll_fd.fd = fd;
            poll_fd.events = POLLOUT;
            poll_fd.revents = 0;
            const int poll_result = poll(&poll_fd, 1, GSR_IPC_SHUTDOWN_SEND_TIMEOUT_MILLISECONDS);
#endif
            if(poll_result == -1 && ipc_is_eintr())
                continue;

            if(poll_result <= 0)
                return false;

            continue;
        }

        return false;
    }
    return true;
}

static bool ipc_client_send_data(gsr_ipc *self, gsr_ipc_client *client, const char *data, size_t size) {
    size_t offset = 0;
    if(client->send_buffer_size == 0) {
        while(offset < size) {
            const ssize_t bytes_written = send(client->fd, data + offset, (int)(size - offset), MSG_NOSIGNAL);
            if(bytes_written > 0) {
                offset += (size_t)bytes_written;
                continue;
            }

            if(bytes_written == -1 && ipc_is_eintr())
                continue;

            if(bytes_written == -1 && ipc_is_wouldblock())
                break;

            return false;
        }
    }

    const size_t bytes_remaining = size - offset;
    if(bytes_remaining == 0)
        return true;

    if(client->send_buffer_size + bytes_remaining > sizeof(client->send_buffer)) {
        gsr_log(GSR_LOG_LEVEL_WARNING, "gsr_ipc: an ipc client isn't reading replies fast enough, disconnecting it");
        return false;
    }

    const bool send_buffer_was_empty = client->send_buffer_size == 0;
    memcpy(client->send_buffer + client->send_buffer_size, data + offset, bytes_remaining);
    client->send_buffer_size += bytes_remaining;
    return !send_buffer_was_empty || ipc_poller_set_write_notify(self, ipc_fd_from_int(client->fd), true);
}

static bool ipc_client_flush_send_buffer(gsr_ipc *self, gsr_ipc_client *client) {
    if(client->send_buffer_size == 0)
        return true;

    size_t offset = 0;
    while(offset < client->send_buffer_size) {
        const ssize_t bytes_written = send(client->fd, client->send_buffer + offset, (int)(client->send_buffer_size - offset), MSG_NOSIGNAL);
        if(bytes_written > 0) {
            offset += (size_t)bytes_written;
            continue;
        }

        if(bytes_written == -1 && ipc_is_eintr())
            continue;

        if(bytes_written == -1 && ipc_is_wouldblock())
            break;

        return false;
    }

    memmove(client->send_buffer, client->send_buffer + offset, client->send_buffer_size - offset);
    client->send_buffer_size -= offset;
    return client->send_buffer_size != 0 || ipc_poller_set_write_notify(self, ipc_fd_from_int(client->fd), false);
}

static bool ipc_client_send_reply(gsr_ipc *self, gsr_ipc_client *client, int64_t id, bool success, const char *error_message, const char *data) {
    char reply[GSR_IPC_MAX_REPLY_SIZE];
    int reply_size = 0;

    if(success && data) {
        char escaped_data[GSR_IPC_MAX_ESCAPED_DATA_SIZE];
        gsr_json_escape_string(escaped_data, sizeof(escaped_data), data);
        reply_size = snprintf(reply, sizeof(reply), "{\"id\":%" PRIi64 ",\"result\":\"ok\",\"data\":\"%s\"}\n", id, escaped_data);
    } else if(success) {
        reply_size = snprintf(reply, sizeof(reply), "{\"id\":%" PRIi64 ",\"result\":\"ok\"}\n", id);
    } else {
        char escaped_error_message[GSR_IPC_MAX_ESCAPED_ERROR_MESSAGE_SIZE];
        gsr_json_escape_string(escaped_error_message, sizeof(escaped_error_message), error_message ? error_message : "");
        reply_size = snprintf(reply, sizeof(reply), "{\"id\":%" PRIi64 ",\"result\":\"error\",\"data\":\"%s\"}\n", id, escaped_error_message);
    }

    if(reply_size < 0 || reply_size >= (int)sizeof(reply)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_ipc: failed to create a reply to request %" PRIi64, id);
        return false;
    }

    return ipc_client_send_data(self, client, reply, reply_size);
}

static bool ipc_request_parse(char *data, size_t size, gsr_ipc_request *request, char *error_message, size_t error_message_size) {
    memset(request, 0, sizeof(*request));
    request->request_end = data + size;

    sj_Reader reader = sj_reader(data, size);
    const sj_Value root = sj_read(&reader);
    if(root.type != SJ_OBJECT) {
        snprintf(error_message, error_message_size, "expected the request to be a json object");
        return false;
    }

    sj_Value id_value;
    sj_Value name_value;
    bool has_id = false;
    bool has_name = false;

    sj_Value key;
    sj_Value value;
    while(sj_iter_object(&reader, root, &key, &value)) {
        if(gsr_json_string_equals(&key, "id")) {
            id_value = value;
            has_id = true;
        } else if(gsr_json_string_equals(&key, "name")) {
            name_value = value;
            has_name = true;
        } else if(gsr_json_string_equals(&key, "data")) {
            request->data = value;
            request->has_data = true;
        }
    }

    if(reader.error) {
        snprintf(error_message, error_message_size, "failed to parse the request: %s", reader.error);
        return false;
    }

    if(!has_id) {
        snprintf(error_message, error_message_size, "the request is missing the 'id' field");
        return false;
    }

    if(!gsr_json_number_to_int64(&id_value, &request->id)) {
        snprintf(error_message, error_message_size, "expected 'id' to be an integer");
        return false;
    }

    if(!has_name) {
        snprintf(error_message, error_message_size, "the request is missing the 'name' field");
        return false;
    }

    if(name_value.type != SJ_STRING) {
        snprintf(error_message, error_message_size, "expected 'name' to be a string");
        return false;
    }

    snprintf(request->name, sizeof(request->name), "%.*s", (int)(name_value.end - name_value.start), name_value.start);
    return true;
}

static bool json_value_to_save_replay_seconds(const sj_Value *value, int *seconds, char *error_message, size_t error_message_size) {
    int64_t data_seconds = 0;
    if(!gsr_json_number_to_int64(value, &data_seconds) || data_seconds <= 0 || data_seconds > INT_MAX) {
        snprintf(error_message, error_message_size, "expected the number of seconds to save to be larger than 0");
        return false;
    }

    *seconds = data_seconds;
    return true;
}

static bool ipc_request_get_save_replay_options(const gsr_ipc_request *request, int *seconds, bool *has_restart_replay, bool *restart_replay, char *error_message, size_t error_message_size) {
    *seconds = GSR_SAVE_REPLAY_SECONDS_FULL;
    *has_restart_replay = false;
    *restart_replay = false;
    if(!request->has_data || request->data.type == SJ_NULL)
        return true;

    if(request->data.type != SJ_OBJECT) {
        snprintf(error_message, error_message_size, "expected 'data' to be an object with the optional fields 'seconds' and 'restart-replay'");
        return false;
    }

    sj_Reader reader = sj_reader(request->data.start, request->request_end - request->data.start);
    const sj_Value data = sj_read(&reader);

    sj_Value key;
    sj_Value value;
    while(sj_iter_object(&reader, data, &key, &value)) {
        if(gsr_json_string_equals(&key, "seconds")) {
            if(value.type == SJ_NULL)
                continue;

            if(!json_value_to_save_replay_seconds(&value, seconds, error_message, error_message_size))
                return false;
        } else if(gsr_json_string_equals(&key, "restart-replay")) {
            if(value.type != SJ_BOOL) {
                snprintf(error_message, error_message_size, "expected 'restart-replay' to be true or false");
                return false;
            }

            *has_restart_replay = true;
            *restart_replay = gsr_json_string_equals(&value, "true");
        }
    }

    if(reader.error) {
        snprintf(error_message, error_message_size, "failed to parse 'data': %s", reader.error);
        return false;
    }

    return true;
}

static bool ipc_request_get_set_paused_state(const gsr_ipc_request *request, bool *paused, char *error_message, size_t error_message_size) {
    if(request->has_data && request->data.type == SJ_BOOL) {
        *paused = gsr_json_string_equals(&request->data, "true");
        return true;
    }

    snprintf(error_message, error_message_size, "expected 'data' to be true to pause or false to unpause");
    return false;
}

static bool json_value_to_volume(const sj_Value *value, int *out, char *error_message, size_t error_message_size) {
    int64_t v = 0;
    if(!gsr_json_number_to_int64(value, &v) || v < 0 || v > 200) {
        snprintf(error_message, error_message_size, "expected volume 0-200");
        return false;
    }
    *out = (int)v;
    return true;
}

static bool ipc_request_get_set_volumes(const gsr_ipc_request *request, int *mic, int *system, int *app, char *error_message, size_t error_message_size) {
    *mic = 100;
    *system = 100;
    *app = 100;
    if(!request->has_data || request->data.type == SJ_NULL)
        return true;
    if(request->data.type != SJ_OBJECT) {
        snprintf(error_message, error_message_size, "expected 'data' to be an object with mic/system/app 0-200");
        return false;
    }
    sj_Reader reader = sj_reader(request->data.start, request->request_end - request->data.start);
    const sj_Value data = sj_read(&reader);
    sj_Value key;
    sj_Value value;
    bool has_any = false;
    while(sj_iter_object(&reader, data, &key, &value)) {
        if(gsr_json_string_equals(&key, "mic")) {
            if(!json_value_to_volume(&value, mic, error_message, error_message_size))
                return false;
            has_any = true;
        } else if(gsr_json_string_equals(&key, "system")) {
            if(!json_value_to_volume(&value, system, error_message, error_message_size))
                return false;
            has_any = true;
        } else if(gsr_json_string_equals(&key, "app")) {
            if(!json_value_to_volume(&value, app, error_message, error_message_size))
                return false;
            has_any = true;
        }
    }
    if(reader.error) {
        snprintf(error_message, error_message_size, "failed to parse 'data': %s", reader.error);
        return false;
    }
    if(!has_any) {
        snprintf(error_message, error_message_size, "expected at least one of mic/system/app 0-200");
        return false;
    }
    return true;
}

static bool ipc_request_name_to_deferred_request_type(const char *name, gsr_ipc_deferred_request_type *type) {
    if(strcmp(name, "stop") == 0) {
        *type = GSR_IPC_DEFERRED_REQUEST_STOP;
        return true;
    }

    if(strcmp(name, "save-replay") == 0) {
        *type = GSR_IPC_DEFERRED_REQUEST_SAVE_REPLAY;
        return true;
    }

    if(strcmp(name, "stop-replay-recording") == 0) {
        *type = GSR_IPC_DEFERRED_REQUEST_STOP_REPLAY_RECORDING;
        return true;
    }

    return false;
}

static const char* deferred_request_already_pending_error(gsr_ipc_deferred_request_type type) {
    switch(type) {
        case GSR_IPC_DEFERRED_REQUEST_STOP:                  return "GPU Screen Recorder is already stopping";
        case GSR_IPC_DEFERRED_REQUEST_SAVE_REPLAY:           return "a replay is already being saved";
        case GSR_IPC_DEFERRED_REQUEST_STOP_REPLAY_RECORDING: return "the recording is already being stopped";
        case GSR_IPC_DEFERRED_REQUEST_TYPE_COUNT:            break;
    }
    return "the request is already being handled";
}

static const char* deferred_request_failed_error(gsr_ipc_deferred_request_type type) {
    switch(type) {
        case GSR_IPC_DEFERRED_REQUEST_STOP:                  return "failed to save the recording";
        case GSR_IPC_DEFERRED_REQUEST_SAVE_REPLAY:           return "failed to save the replay";
        case GSR_IPC_DEFERRED_REQUEST_STOP_REPLAY_RECORDING: return "failed to save the recording";
        case GSR_IPC_DEFERRED_REQUEST_TYPE_COUNT:            break;
    }
    return "the request failed";
}

static bool ipc_set_deferred_request_pending(gsr_ipc *self, gsr_ipc_deferred_request_type type, gsr_ipc_socket_t client_fd, int64_t request_id) {
    ipc_mutex_lock(&self->deferred_requests_mutex);
    gsr_ipc_deferred_request *deferred_request = &self->deferred_requests[type];
    const bool was_empty = deferred_request->state == GSR_IPC_DEFERRED_REQUEST_STATE_EMPTY;
    if(was_empty) {
        deferred_request->state = GSR_IPC_DEFERRED_REQUEST_STATE_PENDING;
        deferred_request->client_fd = client_fd;
        deferred_request->request_id = request_id;
        deferred_request->success = false;
        deferred_request->has_filepath = false;
    }
    ipc_mutex_unlock(&self->deferred_requests_mutex);
    return was_empty;
}

static void ipc_clear_deferred_request(gsr_ipc *self, gsr_ipc_deferred_request_type type) {
    ipc_mutex_lock(&self->deferred_requests_mutex);
    self->deferred_requests[type].state = GSR_IPC_DEFERRED_REQUEST_STATE_EMPTY;
    ipc_mutex_unlock(&self->deferred_requests_mutex);
}

static bool ipc_handle_request(gsr_ipc *self, const gsr_ipc_request *request, char *data_out, size_t data_out_size, char *error_message, size_t error_message_size) {
    if(strcmp(request->name, "stop") == 0)
        return self->handlers.stop(error_message, error_message_size, self->handlers.userdata);

    if(strcmp(request->name, "toggle-pause") == 0)
        return self->handlers.toggle_pause(error_message, error_message_size, self->handlers.userdata);

    if(strcmp(request->name, "set-paused") == 0) {
        bool paused = false;
        if(!ipc_request_get_set_paused_state(request, &paused, error_message, error_message_size))
            return false;

        return self->handlers.set_paused(paused, error_message, error_message_size, self->handlers.userdata);
    }

    if(strcmp(request->name, "toggle-replay-recording") == 0)
        return self->handlers.toggle_replay_recording(error_message, error_message_size, self->handlers.userdata);

    if(strcmp(request->name, "start-replay-recording") == 0)
        return self->handlers.start_replay_recording(error_message, error_message_size, self->handlers.userdata);

    if(strcmp(request->name, "stop-replay-recording") == 0)
        return self->handlers.stop_replay_recording(error_message, error_message_size, self->handlers.userdata);

    if(strcmp(request->name, "save-replay") == 0) {
        int seconds = GSR_SAVE_REPLAY_SECONDS_FULL;
        bool has_restart_replay = false;
        bool restart_replay = false;
        if(!ipc_request_get_save_replay_options(request, &seconds, &has_restart_replay, &restart_replay, error_message, error_message_size))
            return false;

        return self->handlers.save_replay(seconds, has_restart_replay, restart_replay, error_message, error_message_size, self->handlers.userdata);
    }

    if(strcmp(request->name, "set-volumes") == 0) {
        int mic = 100, system = 100, app = 100;
        if(!ipc_request_get_set_volumes(request, &mic, &system, &app, error_message, error_message_size))
            return false;
        if(!self->handlers.set_volumes)
            return false;
        return self->handlers.set_volumes(mic, system, app, error_message, error_message_size, self->handlers.userdata);
    }

    if(strcmp(request->name, "get-level") == 0) {
        if(!self->handlers.get_level) {
            snprintf(error_message, error_message_size, "getting audio levels is not supported");
            return false;
        }
        data_out[0] = '\0';
        return self->handlers.get_level(data_out, data_out_size, error_message, error_message_size, self->handlers.userdata);
    }

    snprintf(error_message, error_message_size, "unknown request name '%s'", request->name);
    return false;
}

static bool ipc_client_on_request(gsr_ipc *self, gsr_ipc_client *client) {
    if(client->request_too_large)
        return ipc_client_send_reply(self, client, 0, false, "the request is too large", NULL);

    if(string_is_only_whitespace(client->request, client->request_size))
        return ipc_client_send_reply(self, client, 0, false, "the request is empty", NULL);

    char error_message[GSR_IPC_MAX_ERROR_MESSAGE_SIZE];
    error_message[0] = '\0';
    char data_out[GSR_IPC_MAX_ESCAPED_DATA_SIZE];
    data_out[0] = '\0';

    gsr_ipc_request request;
    if(!ipc_request_parse(client->request, client->request_size, &request, error_message, sizeof(error_message)))
        return ipc_client_send_reply(self, client, request.id, false, error_message, NULL);

    /* The pending deferred request has to be registered before the handler starts the operation,
       otherwise the operation could finish before the reply to it gets registered */
    gsr_ipc_deferred_request_type deferred_request_type;
    const bool reply_is_deferred = ipc_request_name_to_deferred_request_type(request.name, &deferred_request_type);
    if(reply_is_deferred && !ipc_set_deferred_request_pending(self, deferred_request_type, client->fd, request.id))
        return ipc_client_send_reply(self, client, request.id, false, deferred_request_already_pending_error(deferred_request_type), NULL);

    if(!ipc_handle_request(self, &request, data_out, sizeof(data_out), error_message, sizeof(error_message))) {
        if(reply_is_deferred)
            ipc_clear_deferred_request(self, deferred_request_type);
        return ipc_client_send_reply(self, client, request.id, false, error_message, NULL);
    }

    if(reply_is_deferred)
        return true;

    return ipc_client_send_reply(self, client, request.id, true, NULL, data_out[0] ? data_out : NULL);
}

static bool ipc_client_on_byte(gsr_ipc *self, gsr_ipc_client *client, char c) {
    if(c != '\n') {
        if(client->request_size < GSR_IPC_MAX_REQUEST_SIZE)
            client->request[client->request_size++] = c;
        else
            client->request_too_large = true;
        return true;
    }

    const bool keep_client = ipc_client_on_request(self, client);
    client->request_size = 0;
    client->request_too_large = false;
    return keep_client;
}

static bool ipc_client_receive(gsr_ipc *self, gsr_ipc_client *client) {
    for(;;) {
        char buffer[1024];
        const ssize_t bytes_read = recv(client->fd, buffer, sizeof(buffer), 0);
        if(bytes_read == 0)
            return false;

        if(bytes_read == -1) {
            if(ipc_is_eintr())
                continue;

            return ipc_is_wouldblock();
        }

        for(ssize_t i = 0; i < bytes_read; ++i) {
            if(!ipc_client_on_byte(self, client, buffer[i]))
                return false;
        }
    }
}

static void ipc_add_client(gsr_ipc *self, gsr_ipc_fd_t client_fd) {
    if(self->num_clients == GSR_IPC_MAX_CLIENTS) {
        gsr_log(GSR_LOG_LEVEL_WARNING, "gsr_ipc: too many ipc clients are connected, rejecting the new connection");
        ipc_close_fd(client_fd);
        return;
    }

    if(!fd_set_cloexec(client_fd) || !fd_set_nonblocking(client_fd) || !ipc_poller_add(self, client_fd)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_ipc: failed to setup the ipc client socket, error: %d", (int)ipc_sock_errno());
        ipc_close_fd(client_fd);
        return;
    }

    gsr_ipc_client *client = &self->clients[self->num_clients];
    client->fd = client_fd;
    client->request_size = 0;
    client->request_too_large = false;
    client->send_buffer_size = 0;
    ++self->num_clients;
}

static void ipc_accept_clients(gsr_ipc *self) {
    for(;;) {
        const gsr_ipc_fd_t client_fd = accept(ipc_fd_from_int(self->socket_fd), NULL, NULL);
        if(client_fd == GSR_IPC_INVALID_FD) {
            if(ipc_is_eintr())
                continue;
            return;
        }

        ipc_add_client(self, client_fd);
    }
}

static void ipc_remove_client(gsr_ipc *self, int index) {
    const gsr_ipc_socket_t client_fd = self->clients[index].fd;

    ipc_mutex_lock(&self->deferred_requests_mutex);
    for(int i = 0; i < GSR_IPC_DEFERRED_REQUEST_TYPE_COUNT; ++i) {
        if(self->deferred_requests[i].state != GSR_IPC_DEFERRED_REQUEST_STATE_EMPTY && self->deferred_requests[i].client_fd == client_fd)
            self->deferred_requests[i].state = GSR_IPC_DEFERRED_REQUEST_STATE_EMPTY;
    }
    ipc_mutex_unlock(&self->deferred_requests_mutex);

#ifdef _WIN32
    ipc_poller_remove(self, ipc_fd_from_int(client_fd));
#endif
    ipc_close_fd(client_fd);
    for(int i = index; i < self->num_clients - 1; ++i) {
        self->clients[i] = self->clients[i + 1];
    }
    --self->num_clients;
}

static int ipc_find_client_index_by_fd(const gsr_ipc *self, gsr_ipc_fd_t fd) {
    for(int i = 0; i < self->num_clients; ++i) {
        if(ipc_fd_from_int(self->clients[i].fd) == fd)
            return i;
    }
    return -1;
}

static void ipc_send_completed_request_replies(gsr_ipc *self) {
    for(int i = 0; i < GSR_IPC_DEFERRED_REQUEST_TYPE_COUNT; ++i) {
        ipc_mutex_lock(&self->deferred_requests_mutex);
        const gsr_ipc_deferred_request deferred_request = self->deferred_requests[i];
        if(deferred_request.state == GSR_IPC_DEFERRED_REQUEST_STATE_COMPLETED)
            self->deferred_requests[i].state = GSR_IPC_DEFERRED_REQUEST_STATE_EMPTY;
        ipc_mutex_unlock(&self->deferred_requests_mutex);

        if(deferred_request.state != GSR_IPC_DEFERRED_REQUEST_STATE_COMPLETED)
            continue;

        const int client_index = ipc_find_client_index_by_fd(self, deferred_request.client_fd);
        if(client_index == -1)
            continue;

        const char *error_message = deferred_request_failed_error(i);
        const char *filepath = deferred_request.has_filepath ? deferred_request.filepath : NULL;
        if(!ipc_client_send_reply(self, &self->clients[client_index], deferred_request.request_id, deferred_request.success, error_message, filepath))
            ipc_remove_client(self, client_index);
    }
}

static void ipc_fail_pending_requests(gsr_ipc *self) {
    for(int i = 0; i < GSR_IPC_DEFERRED_REQUEST_TYPE_COUNT; ++i) {
        ipc_mutex_lock(&self->deferred_requests_mutex);
        const gsr_ipc_deferred_request deferred_request = self->deferred_requests[i];
        self->deferred_requests[i].state = GSR_IPC_DEFERRED_REQUEST_STATE_EMPTY;
        ipc_mutex_unlock(&self->deferred_requests_mutex);

        if(deferred_request.state != GSR_IPC_DEFERRED_REQUEST_STATE_PENDING)
            continue;

        const int client_index = ipc_find_client_index_by_fd(self, deferred_request.client_fd);
        if(client_index == -1)
            continue;

        if(!ipc_client_send_reply(self, &self->clients[client_index], deferred_request.request_id, false, "GPU Screen Recorder exited before the request finished", NULL))
            ipc_remove_client(self, client_index);
    }
}

static void ipc_flush_clients_blocking(gsr_ipc *self) {
    for(int i = 0; i < self->num_clients; ++i) {
        gsr_ipc_client *client = &self->clients[i];
        if(client->send_buffer_size > 0)
            ipc_send_all_blocking(ipc_fd_from_int(client->fd), client->send_buffer, client->send_buffer_size);
        client->send_buffer_size = 0;
    }
}

static int ipc_drain_wakeup_pipe(gsr_ipc *self) {
    int wakeup_flags = 0;
    for(;;) {
        char buffer[64];
#ifdef _WIN32
        const ssize_t bytes_read = recv((SOCKET)self->wakeup_pipe[0], buffer, sizeof(buffer), 0);
#else
        const ssize_t bytes_read = read(self->wakeup_pipe[0], buffer, sizeof(buffer));
#endif
        if(bytes_read == -1 && ipc_is_eintr())
            continue;

        if(bytes_read <= 0)
            break;

        for(ssize_t i = 0; i < bytes_read; ++i) {
            if(buffer[i] == 'q')
                wakeup_flags |= GSR_IPC_WAKEUP_QUIT;
            else if(buffer[i] == 'c')
                wakeup_flags |= GSR_IPC_WAKEUP_COMPLETED_REQUEST;
        }
    }
    return wakeup_flags;
}

static void ipc_wakeup_thread(gsr_ipc *self, char wakeup_value) {
    ssize_t bytes_written = 0;
    do {
#ifdef _WIN32
        bytes_written = send((SOCKET)self->wakeup_pipe[1], &wakeup_value, 1, 0);
#else
        bytes_written = write(self->wakeup_pipe[1], &wakeup_value, 1);
#endif
    } while(bytes_written == -1 && ipc_is_eintr());

    if(bytes_written == -1)
        gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_ipc: failed to wake up the ipc thread, error: %d", (int)ipc_sock_errno());
}

static void* ipc_thread(void *userdata) {
    gsr_ipc *self = userdata;
    gsr_ipc_event events[GSR_IPC_MAX_EVENTS];
    bool running = true;

    while(running) {
        const int num_events = ipc_poller_wait(self, events, GSR_IPC_MAX_EVENTS);
        if(num_events == -1) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_ipc: failed to wait for ipc events, error: %s", strerror(errno));
            break;
        }

        for(int i = 0; i < num_events; ++i) {
            if(events[i].fd == ipc_fd_from_int(self->wakeup_pipe[0])) {
                if(events[i].error) {
                    running = false;
                    continue;
                }
                const int wakeup_flags = ipc_drain_wakeup_pipe(self);
                if(wakeup_flags & GSR_IPC_WAKEUP_COMPLETED_REQUEST)
                    ipc_send_completed_request_replies(self);
                if(wakeup_flags & GSR_IPC_WAKEUP_QUIT)
                    running = false;
                continue;
            }

            if(events[i].fd == ipc_fd_from_int(self->socket_fd)) {
                if(events[i].error) {
                    running = false;
                    continue;
                }
                ipc_accept_clients(self);
                continue;
            }

            const int client_index = ipc_find_client_index_by_fd(self, events[i].fd);
            if(client_index == -1)
                continue;

            if(events[i].error) {
                ipc_remove_client(self, client_index);
                continue;
            }

            gsr_ipc_client *client = &self->clients[client_index];
            bool keep_client = true;
            if(events[i].readable)
                keep_client = ipc_client_receive(self, client);
            if(keep_client && events[i].writable)
                keep_client = ipc_client_flush_send_buffer(self, client);

            if(!keep_client)
                ipc_remove_client(self, client_index);
        }
    }

    ipc_send_completed_request_replies(self);
    ipc_fail_pending_requests(self);
    ipc_flush_clients_blocking(self);
    return NULL;
}

static bool ipc_socket_filepath_in_use(const char *socket_filepath) {
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", socket_filepath);

#ifdef _WIN32
    const gsr_ipc_fd_t fd = socket(AF_UNIX, SOCK_STREAM, 0);
#else
    const gsr_ipc_fd_t fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
#endif
    if(fd == GSR_IPC_INVALID_FD)
        return true;

    const bool in_use = connect(fd, (const struct sockaddr*)&addr, sizeof(addr)) == 0;
    ipc_close_fd(fd);
    return in_use;
}

/* Removes the socket that a GPU Screen Recorder instance that was killed left behind, so the same ipc socket path can be used again */
static bool ipc_remove_unused_socket(const char *socket_filepath) {
#ifdef _WIN32
    DWORD attrs = GetFileAttributesA(socket_filepath);
    if(attrs == INVALID_FILE_ATTRIBUTES)
        return true;

    if(ipc_socket_filepath_in_use(socket_filepath)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_ipc_init: another program is already listening on \"%s\"", socket_filepath);
        return false;
    }

    DeleteFileA(socket_filepath);
    return true;
#else
    struct stat file_stat;
    if(lstat(socket_filepath, &file_stat) == -1)
        return true;

    if(!S_ISSOCK(file_stat.st_mode)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_ipc_init: can't use \"%s\" as the ipc socket path because a file that isn't a socket already exists there", socket_filepath);
        return false;
    }

    if(ipc_socket_filepath_in_use(socket_filepath)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_ipc_init: another program is already listening on \"%s\"", socket_filepath);
        return false;
    }

    unlink(socket_filepath);
    return true;
#endif
}

static bool ipc_bind(gsr_ipc *self, const struct sockaddr_un *addr) {
    if(!ipc_remove_unused_socket(self->socket_filepath))
        return false;

#ifdef _WIN32
    const int bind_result = bind((SOCKET)self->socket_fd, (const struct sockaddr*)addr, sizeof(*addr));
    const int bind_error = (int)ipc_sock_errno();
#else
    const mode_t prev_mask = umask(0777 & ~GSR_IPC_SOCKET_MODE);
    const int bind_result = bind(self->socket_fd, (const struct sockaddr*)addr, sizeof(*addr));
    const int bind_error = errno;
    umask(prev_mask);
#endif

    if(bind_result == -1) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_ipc_init: failed to bind the ipc socket to \"%s\", error: %d", self->socket_filepath, bind_error);
        return false;
    }

    self->socket_bound = true;
    return true;
}

static void ipc_close(gsr_ipc *self) {
    for(int i = 0; i < self->num_clients; ++i) {
        ipc_close_fd(self->clients[i].fd);
    }
    self->num_clients = 0;

    for(int i = 0; i < 2; ++i) {
        if(self->wakeup_pipe[i] != -1) {
            ipc_close_fd(self->wakeup_pipe[i]);
            self->wakeup_pipe[i] = -1;
        }
    }

    if(self->poll_fd != -1) {
#ifdef _WIN32
        ipc_poller_deinit(self);
#else
        close(self->poll_fd);
        self->poll_fd = -1;
#endif
    }

    if(self->socket_fd != -1) {
        ipc_close_fd(self->socket_fd);
        self->socket_fd = -1;
    }

    if(self->socket_bound) {
#ifdef _WIN32
        DeleteFileA(self->socket_filepath);
#else
        unlink(self->socket_filepath);
#endif
        self->socket_bound = false;
    }

    if(self->deferred_requests_mutex_created) {
        ipc_mutex_destroy(&self->deferred_requests_mutex);
        self->deferred_requests_mutex_created = false;
    }
#ifdef _WIN32
    WSACleanup();
#endif
}

int gsr_ipc_init(gsr_ipc *self, const char *socket_filepath) {
    memset(self, 0, sizeof(*self));
    self->socket_fd = -1;
    self->poll_fd = -1;
    self->wakeup_pipe[0] = -1;
    self->wakeup_pipe[1] = -1;

#ifdef _WIN32
    WSADATA wsa_data;
    if(WSAStartup(MAKEWORD(2, 2), &wsa_data) != 0) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_ipc_init: WSAStartup failed");
        return GSR_ERROR_GENERIC;
    }
#endif

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if(snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", socket_filepath) >= (int)sizeof(addr.sun_path)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_ipc_init: the ipc socket path is too long, it can be at most %d characters: \"%s\"", (int)sizeof(addr.sun_path) - 1, socket_filepath);
        goto err;
    }

    snprintf(self->socket_filepath, sizeof(self->socket_filepath), "%s", socket_filepath);

    if(ipc_mutex_init(&self->deferred_requests_mutex) != 0) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_ipc_init: failed to create the deferred requests mutex");
        goto err;
    }
    self->deferred_requests_mutex_created = true;

#ifdef _WIN32
    if(ipc_create_wakeup_pair(self->wakeup_pipe) == -1) {
#else
    if(pipe(self->wakeup_pipe) == -1) {
#endif
        gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_ipc_init: failed to create the ipc wakeup pipe, error: %d", (int)ipc_sock_errno());
        self->wakeup_pipe[0] = -1;
        self->wakeup_pipe[1] = -1;
        goto err;
    }

    if(!fd_set_cloexec(ipc_fd_from_int(self->wakeup_pipe[0])) || !fd_set_cloexec(ipc_fd_from_int(self->wakeup_pipe[1])) || !fd_set_nonblocking(ipc_fd_from_int(self->wakeup_pipe[0]))) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_ipc_init: failed to setup the ipc wakeup pipe, error: %d", (int)ipc_sock_errno());
        goto err;
    }

#ifdef _WIN32
    const SOCKET listen_sock = socket(AF_UNIX, SOCK_STREAM, 0);
    if(listen_sock != INVALID_SOCKET) {
        if(!fd_set_nonblocking(listen_sock)) {
            closesocket(listen_sock);
            self->socket_fd = -1;
        } else {
            self->socket_fd = (gsr_ipc_socket_t)listen_sock;
        }
    } else {
        self->socket_fd = -1;
    }
#else
    self->socket_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
#endif
    if(self->socket_fd == -1) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_ipc_init: failed to create the ipc socket, error: %d", (int)ipc_sock_errno());
        goto err;
    }

    if(!ipc_poller_init(self))
        goto err;

    if(!ipc_poller_add(self, ipc_fd_from_int(self->wakeup_pipe[0])) || !ipc_poller_add(self, ipc_fd_from_int(self->socket_fd))) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_ipc_init: failed to register the ipc sockets for events, error: %d", (int)ipc_sock_errno());
        goto err;
    }

    if(!ipc_bind(self, &addr))
        goto err;

    if(listen(self->socket_fd, GSR_IPC_MAX_CLIENTS) == -1) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_ipc_init: failed to listen on the ipc socket, error: %d", (int)ipc_sock_errno());
        goto err;
    }

    self->initialized = true;
    return GSR_ERROR_OK;

    err:
    ipc_close(self);
    return GSR_ERROR_GENERIC;
}

void gsr_ipc_deinit(gsr_ipc *self) {
    if(!self->initialized)
        return;

    atomic_store(&self->shutting_down, true);
    gsr_ipc_stop(self);
    ipc_close(self);
    self->initialized = false;
}

int gsr_ipc_start(gsr_ipc *self, const gsr_ipc_handlers *handlers) {
    if(!self->initialized)
        return GSR_ERROR_OK;

    self->handlers = *handlers;
    atomic_store(&self->shutting_down, false);

#ifdef _WIN32
    if(!platform_thread_create(&self->thread, ipc_thread, self)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_ipc_start: failed to create the ipc thread");
        return GSR_ERROR_GENERIC;
    }
#else
    /* Block all signals in the ipc thread to keep the signal handlers running on the main thread */
    sigset_t all_signals;
    sigset_t prev_signals;
    sigfillset(&all_signals);
    pthread_sigmask(SIG_SETMASK, &all_signals, &prev_signals);
    const int thread_create_result = pthread_create(&self->thread, NULL, ipc_thread, self);
    pthread_sigmask(SIG_SETMASK, &prev_signals, NULL);

    if(thread_create_result != 0) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_ipc_start: failed to create the ipc thread, error: %s", strerror(thread_create_result));
        return GSR_ERROR_GENERIC;
    }
#endif

    self->thread_running = true;
    return GSR_ERROR_OK;
}

void gsr_ipc_stop(gsr_ipc *self) {
    if(!self->thread_running)
        return;

    atomic_store(&self->shutting_down, true);
    ipc_wakeup_thread(self, 'q');
#ifdef _WIN32
    platform_thread_join(self->thread, NULL);
#else
    pthread_join(self->thread, NULL);
#endif
    self->thread_running = false;
}

void gsr_ipc_complete_request(gsr_ipc *self, gsr_ipc_deferred_request_type type, bool success, const char *filepath) {
    if(!self->initialized || atomic_load(&self->shutting_down) || !self->thread_running)
        return;

    ipc_mutex_lock(&self->deferred_requests_mutex);
    gsr_ipc_deferred_request *deferred_request = &self->deferred_requests[type];
    const bool was_pending = deferred_request->state == GSR_IPC_DEFERRED_REQUEST_STATE_PENDING;
    if(was_pending) {
        deferred_request->state = GSR_IPC_DEFERRED_REQUEST_STATE_COMPLETED;
        deferred_request->success = success;
        deferred_request->has_filepath = filepath != NULL;
        if(filepath)
            snprintf(deferred_request->filepath, sizeof(deferred_request->filepath), "%s", filepath);
    }
    ipc_mutex_unlock(&self->deferred_requests_mutex);

    if(was_pending)
        ipc_wakeup_thread(self, 'c');
}
