#include "ipc.h"

#include <sys/socket.h>

#include <errno.h>
#include <string.h>

void ipc_init(ipc *self, int socket_fd) {
    memset(self, 0, sizeof(*self));
    self->socket_fd = socket_fd;
}

static void discard_buffered_bytes(ipc *self, size_t count) {
    memmove(self->buffer, self->buffer + count, self->buffer_size - count);
    self->buffer_size -= count;
}

static void skip_rest_of_too_long_line(ipc *self) {
    const char *newline = memchr(self->buffer, '\n', self->buffer_size);
    if (!newline) {
        self->buffer_size = 0;
        return;
    }
    discard_buffered_bytes(self, (size_t)(newline - self->buffer) + 1);
    self->skipping_too_long_line = false;
}

bool ipc_receive(ipc *self) {
    const ssize_t received = recv(self->socket_fd, self->buffer + self->buffer_size,
                                  sizeof(self->buffer) - self->buffer_size, MSG_DONTWAIT);
    if (received == 0)
        return false;
    if (received < 0)
        return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;

    self->buffer_size += (size_t)received;
    if (self->skipping_too_long_line)
        skip_rest_of_too_long_line(self);
    return true;
}

ipc_line_status ipc_pop_line(ipc *self, char *line, size_t line_capacity) {
    const char *newline = memchr(self->buffer, '\n', self->buffer_size);
    if (!newline) {
        if (self->buffer_size < sizeof(self->buffer))
            return IPC_LINE_NOT_AVAILABLE;
        self->buffer_size = 0;
        self->skipping_too_long_line = true;
        return IPC_LINE_TOO_LONG;
    }

    const size_t line_length = (size_t)(newline - self->buffer);
    if (line_length >= line_capacity) {
        discard_buffered_bytes(self, line_length + 1);
        return IPC_LINE_TOO_LONG;
    }

    memcpy(line, self->buffer, line_length);
    line[line_length] = '\0';
    discard_buffered_bytes(self, line_length + 1);
    return IPC_LINE_AVAILABLE;
}

static bool send_all(int socket_fd, const char *data, size_t size) {
    while (size > 0) {
        const ssize_t sent = send(socket_fd, data, size, MSG_NOSIGNAL);
        if (sent < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        data += sent;
        size -= (size_t)sent;
    }
    return true;
}

static ssize_t send_with_fd(int socket_fd, const char *data, size_t size, int fd_to_send) {
    union {
        char buffer[CMSG_SPACE(sizeof(int))];
        struct cmsghdr align;
    } control;
    memset(&control, 0, sizeof(control));

    struct iovec iov = { .iov_base = (void*)data, .iov_len = size };
    struct msghdr msg = {
        .msg_iov        = &iov,
        .msg_iovlen     = 1,
        .msg_control    = control.buffer,
        .msg_controllen = sizeof(control.buffer),
    };

    struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
    cmsg->cmsg_level = SOL_SOCKET;
    cmsg->cmsg_type = SCM_RIGHTS;
    cmsg->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(cmsg), &fd_to_send, sizeof(int));

    ssize_t sent;
    do {
        sent = sendmsg(socket_fd, &msg, MSG_NOSIGNAL);
    } while (sent < 0 && errno == EINTR);
    return sent;
}

bool ipc_send(ipc *self, const char *message, int fd_to_send) {
    const size_t size = strlen(message);
    if (fd_to_send < 0)
        return send_all(self->socket_fd, message, size);

    const ssize_t sent = send_with_fd(self->socket_fd, message, size, fd_to_send);
    if (sent <= 0)
        return false;
    return send_all(self->socket_fd, message + sent, size - (size_t)sent);
}
