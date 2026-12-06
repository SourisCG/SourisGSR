#ifndef GSR_IPC_H
#define GSR_IPC_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>

#define IPC_MAX_LINE_LENGTH (PATH_MAX + 16384)

typedef enum {
    IPC_LINE_NOT_AVAILABLE,
    IPC_LINE_AVAILABLE,
    IPC_LINE_TOO_LONG,
} ipc_line_status;

typedef struct {
    int socket_fd;
    char buffer[IPC_MAX_LINE_LENGTH];
    size_t buffer_size;
    bool skipping_too_long_line;
} ipc;

void ipc_init(ipc *self, int socket_fd);
bool ipc_receive(ipc *self);
ipc_line_status ipc_pop_line(ipc *self, char *line, size_t line_capacity);
bool ipc_send(ipc *self, const char *message, int fd_to_send);

#endif
