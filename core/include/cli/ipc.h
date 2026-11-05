#ifndef GSR_CLI_IPC_H
#define GSR_CLI_IPC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <limits.h>

#ifndef _WIN32
#include <pthread.h>
#else
#include "../platform/platform.h"
typedef platform_thread_t pthread_t;
typedef platform_mutex_t pthread_mutex_t;
#endif

#define GSR_IPC_MAX_CLIENTS 8
#define GSR_IPC_MAX_REQUEST_SIZE 4096
#define GSR_IPC_MAX_ERROR_MESSAGE_SIZE 256
#define GSR_IPC_MAX_ESCAPED_ERROR_MESSAGE_SIZE (GSR_IPC_MAX_ERROR_MESSAGE_SIZE*6)
#define GSR_IPC_MAX_ESCAPED_DATA_SIZE PATH_MAX
#define GSR_IPC_MAX_REPLY_SIZE (GSR_IPC_MAX_ESCAPED_ERROR_MESSAGE_SIZE + GSR_IPC_MAX_ESCAPED_DATA_SIZE + 128)
#define GSR_IPC_CLIENT_SEND_BUFFER_SIZE (GSR_IPC_MAX_REPLY_SIZE*2)

/*
    These are called from the ipc thread while the recording is running.
    Return false and write a message to |error_message| to reply to the request with an error.
    The reply to the requests that match a |gsr_ipc_deferred_request_type| is not sent when the handler
    succeeds. It's sent when the matching gsr_ipc_complete_request is called.
*/
typedef struct {
    bool (*stop)(char *error_message, size_t error_message_size, void *userdata);
    bool (*toggle_pause)(char *error_message, size_t error_message_size, void *userdata);
    bool (*is_paused)(bool *paused, char *error_message, size_t error_message_size, void *userdata);
    bool (*save_replay)(int seconds, char *error_message, size_t error_message_size, void *userdata);
    bool (*screenshot)(const char *path, char *error_message, size_t error_message_size, void *userdata);
    bool (*start_replay_recording)(char *error_message, size_t error_message_size, void *userdata);
    bool (*stop_replay_recording)(char *error_message, size_t error_message_size, void *userdata);
    bool (*toggle_replay_recording)(char *error_message, size_t error_message_size, void *userdata);
    bool (*is_replay_recording)(bool *recording, char *error_message, size_t error_message_size, void *userdata);
    void *userdata;
} gsr_ipc_callbacks;

typedef enum {
    GSR_IPC_DEFERRED_REQUEST_REPLAY_SAVED,
    GSR_IPC_DEFERRED_REQUEST_REPLAY_STARTED,
    GSR_IPC_DEFERRED_REQUEST_REPLAY_STOPPED,
} gsr_ipc_deferred_request_type;

typedef struct {
    int socket_fd;
    pthread_t thread;
    bool thread_created;
    gsr_ipc_callbacks callbacks;
    pthread_mutex_t mutex;
} gsr_ipc;

int gsr_ipc_init(gsr_ipc *self, const gsr_ipc_callbacks *callbacks);
void gsr_ipc_deinit(gsr_ipc *self);
void gsr_ipc_complete_request(gsr_ipc *self, gsr_ipc_deferred_request_type type, const char *filepath);

#endif /* GSR_CLI_IPC_H */
