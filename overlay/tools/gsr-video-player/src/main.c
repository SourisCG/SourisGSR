#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0602
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <afunix.h>
#include <windows.h>
#pragma comment(lib, "ws2_32.lib")
#else
#define _GNU_SOURCE
#include "egl_context.h"
#include <limits.h>
#include <poll.h>
#endif

#include "gpu_device.h"
#include "ipc.h"
#include "player.h"
#include "media_size.h"
#include "shared_texture.h"
#include "utils.h"

#include "driver_setup.h"

#include <errno.h>
#include <float.h>
#include <inttypes.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <locale.h>

#ifdef _WIN32
#define strdup _strdup
#endif

#define PLAYBACK_PROGRESS_EVENT_INTERVAL_US (200 * 1000)
#define MAX_PLAY_RANGES 256
#define MAX_PLAY_RANGE_SECONDS 1e9

typedef struct {
    ipc ipc;
    gpu_device gpu;
#ifndef _WIN32
    egl_context egl;
#endif
    shared_texture output;
    player *player;
    uint64_t next_playback_progress_event_us;
    struct {
        char *filepath;
        media_size size;
        bool size_opened;
    } media;
} video_server;

#ifndef _WIN32
static bool parse_fd(const char *str, int *fd) {
    char *end = NULL;
    errno = 0;
    const long value = strtol(str, &end, 10);
    if (errno != 0 || end == str || *end != '\0' || value < 0 || value > INT_MAX)
        return false;
    *fd = (int)value;
    return true;
}
#endif

#ifdef _WIN32
static ipc_socket_t connect_socket_path(const char *path) {
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    const size_t path_length = strlen(path);
    if (path_length >= sizeof(addr.sun_path))
        return INVALID_SOCKET;
    memcpy(addr.sun_path, path, path_length + 1);
    const int addr_length = (int)(offsetof(struct sockaddr_un, sun_path) + path_length + 1);

    for (int waited_ms = 0; waited_ms < 5000; waited_ms += 10) {
        const ipc_socket_t socket_fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (socket_fd == INVALID_SOCKET)
            return INVALID_SOCKET;

        if (connect(socket_fd, (struct sockaddr*)&addr, addr_length) == 0)
            return socket_fd;

        const int error = WSAGetLastError();
        closesocket(socket_fd);
        if (error != WSAECONNREFUSED && error != WSAEWOULDBLOCK && error != ERROR_FILE_NOT_FOUND) {
            WSASetLastError(error);
            return INVALID_SOCKET;
        }
        Sleep(10);
    }
    WSASetLastError(WSAECONNREFUSED);
    return INVALID_SOCKET;
}
#endif

static bool parse_number_prefix(const char *str, char **end, double min, double max, double *value) {
    errno = 0;
    const double parsed = strtod(str, end);
    if (errno != 0 || *end == str || !(parsed >= min && parsed <= max))
        return false;
    *value = parsed;
    return true;
}

static bool parse_fraction(const char *str, double *value) {
    char *end = NULL;
    return parse_number_prefix(str, &end, 0.0, 1.0, value) && *end == '\0';
}

static bool parse_seconds(const char *str, double *value) {
    char *end = NULL;
    return parse_number_prefix(str, &end, 0.0, DBL_MAX, value) && *end == '\0';
}

static bool parse_signed_seconds(const char *str, double *value) {
    char *end = NULL;
    return parse_number_prefix(str, &end, -DBL_MAX, DBL_MAX, value) && *end == '\0';
}

static bool parse_int(const char *str, int *value) {
    char *end = NULL;
    errno = 0;
    const long number = strtol(str, &end, 10);
    if (end == str || *end != '\0' || errno != 0 || number < INT_MIN || number > INT_MAX)
        return false;

    *value = (int)number;
    return true;
}

static bool parse_bool(const char *str, bool *value) {
    if (strcmp(str, "true") == 0) {
        *value = true;
        return true;
    }
    if (strcmp(str, "false") == 0) {
        *value = false;
        return true;
    }
    return false;
}

static void send_ok(video_server *self) {
    ipc_send(&self->ipc, "ok\n", -1);
}

static void send_error(video_server *self, const char *error) {
    char response[256];
    snprintf(response, sizeof(response), "error %s\n", error);
    ipc_send(&self->ipc, response, -1);
}

static void send_play_response(video_server *self) {
#ifdef _WIN32
    char response[512];
    snprintf(response, sizeof(response), "ok %d %d 0 0 0 0 %.3f %s\n",
             self->output.width, self->output.height,
             player_get_duration_seconds(self->player), self->output.name);
    ipc_send(&self->ipc, response, -1);
#else
    const dmabuf_plane *dmabuf = &self->output.dmabuf;
    char response[256];
    snprintf(response, sizeof(response), "ok %d %d %" PRIu32 " %" PRId32 " %" PRId32 " %" PRIu64 " %.3f\n",
             self->output.width, self->output.height, dmabuf->fourcc, dmabuf->stride, dmabuf->offset, dmabuf->modifier,
             player_get_duration_seconds(self->player));
    ipc_send(&self->ipc, response, dmabuf->fd);
#endif
}

static void send_playback_progress_event(video_server *self) {
    char event[128];
    snprintf(event, sizeof(event), "event playback-progress %.3f %.3f %d\n",
             player_get_position_seconds(self->player), player_get_duration_seconds(self->player), player_is_paused(self->player));
    ipc_send(&self->ipc, event, -1);
}

static void stop_player(video_server *self) {
    player_destroy(self->player);
    self->player = NULL;

    if (self->media.size_opened)
        media_size_close(&self->media.size);
    self->media.size_opened = false;
    free(self->media.filepath);
    self->media.filepath = NULL;
}

static bool ensure_output_size(video_server *self, int width, int height) {
    if (shared_texture_has_size(&self->output, width, height))
        return true;
    shared_texture_deinit(&self->output);
#ifdef _WIN32
    return shared_texture_init(&self->output, NULL, width, height);
#else
    return shared_texture_init(&self->output, &self->egl, width, height);
#endif
}

static void handle_play(video_server *self, const char *argument) {
    stop_player(self);
    char *filepath = NULL;
    double start_seconds = 0.0;
    if (!parse_number_prefix(argument, &filepath, 0.0, DBL_MAX, &start_seconds) || *filepath != ' ' || filepath[1] == '\0') {
        send_error(self, "expected <start-seconds> <file-path>");
        return;
    }
    ++filepath;

    const char *error = NULL;
#ifdef _WIN32
    self->player = player_create(filepath, &self->gpu, NULL, &error);
#else
    self->player = player_create(filepath, &self->gpu, &self->egl, &error);
#endif
    if (!self->player) {
        send_error(self, error);
        return;
    }

    self->media.filepath = strdup(filepath);
    if (!self->media.filepath) {
        stop_player(self);
        send_error(self, "out of memory");
        return;
    }

    int width = 0;
    int height = 0;
    player_get_video_size(self->player, &width, &height);
    if (width <= 0 || height <= 0) {
        stop_player(self);
        send_error(self, "invalid video size");
        return;
    }

    if (!ensure_output_size(self, width, height)) {
        stop_player(self);
        send_error(self, "failed to create output texture");
        return;
    }

    if (start_seconds > 0.0)
        player_seek_to_seconds(self->player, start_seconds, PLAYER_SEEK_EXACT);

    shared_texture_clear(&self->output);
    send_play_response(self);
    self->next_playback_progress_event_us = 0;
}

static void handle_stop(video_server *self, const char *argument) {
    if (argument[0] != '\0') {
        send_error(self, "stop takes no arguments");
        return;
    }
    stop_player(self);
    send_ok(self);
}

static void handle_player_bool_command(video_server *self, const char *argument, void (*apply)(player *player, bool value)) {
    bool value = false;
    if (!parse_bool(argument, &value)) {
        send_error(self, "expected true or false");
        return;
    }
    if (!self->player) {
        send_error(self, "not playing");
        return;
    }
    apply(self->player, value);
    send_ok(self);
}

static void handle_seek(video_server *self, const char *argument, player_seek_mode mode) {
    double seconds = 0.0;
    if (!parse_seconds(argument, &seconds)) {
        send_error(self, "expected a position in seconds");
        return;
    }
    if (!self->player) {
        send_error(self, "not playing");
        return;
    }
    if (!player_seek_to_seconds(self->player, seconds, mode)) {
        send_error(self, "the video duration is unknown");
        return;
    }
    send_ok(self);
}

static void handle_seek_relative(video_server *self, const char *argument, void (*seek_relative)(player *player, double seconds)) {
    double seconds = 0.0;
    if (!parse_signed_seconds(argument, &seconds)) {
        send_error(self, "expected a number of seconds");
        return;
    }
    if (!self->player) {
        send_error(self, "not playing");
        return;
    }
    seek_relative(self->player, seconds);
    send_ok(self);
}

static void handle_step_frames(video_server *self, const char *argument) {
    int num_frames = 0;
    if (!parse_int(argument, &num_frames)) {
        send_error(self, "expected a number of frames");
        return;
    }
    if (!self->player) {
        send_error(self, "not playing");
        return;
    }
    player_step_frames(self->player, num_frames);
    send_ok(self);
}

static void append_char(char *buffer, size_t buffer_size, size_t *length, char c) {
    if (*length + 1 >= buffer_size)
        return;
    buffer[(*length)++] = c;
    buffer[*length] = '\0';
}

static void append_single_line(char *buffer, size_t buffer_size, size_t *length, const char *str) {
    for (const char *c = str; *c != '\0'; ++c) {
        append_char(buffer, buffer_size, length, (*c == '\t' || *c == '\n' || *c == '\r') ? ' ' : *c);
    }
}

static void handle_get_audio_tracks(video_server *self, const char *argument) {
    (void)argument;
    if (!self->player) {
        send_error(self, "not playing");
        return;
    }

    char response[IPC_MAX_LINE_LENGTH];
    const size_t content_size = sizeof(response) - 1;
    const int num_tracks = player_get_num_audio_tracks(self->player);
    size_t length = (size_t)snprintf(response, content_size, "ok %d", num_tracks);
    for (int i = 0; i < num_tracks; ++i) {
        char stream_index[32];
        snprintf(stream_index, sizeof(stream_index), "%d ", player_get_audio_track_stream_index(self->player, i));
        append_char(response, content_size, &length, '\t');
        append_single_line(response, content_size, &length, stream_index);
        append_single_line(response, content_size, &length, player_get_audio_track_title(self->player, i));
    }
    append_char(response, sizeof(response), &length, '\n');
    ipc_send(&self->ipc, response, -1);
}

static void handle_set_audio_tracks(video_server *self, const char *argument) {
    if (!self->player) {
        send_error(self, "not playing");
        return;
    }

    int track_index = 0;
    for (const char *c = argument; *c != '\0'; ++c) {
        if (*c == '0' || *c == '1')
            player_set_audio_track_enabled(self->player, track_index++, *c == '1');
        else if (*c != ',')
            break;
    }
    send_ok(self);
}

static void handle_set_audio_track_volumes(video_server *self, const char *argument) {
    if (!self->player) {
        send_error(self, "not playing");
        return;
    }

    int track_index = 0;
    for (const char *str = argument; *str != '\0'; ++track_index) {
        char *end = NULL;
        double volume = 0.0;
        if (!parse_number_prefix(str, &end, 0.0, 1.0, &volume) || (*end != ',' && *end != '\0')) {
            send_error(self, "expected volumes between 0 and 1 separated by ','");
            return;
        }

        player_set_audio_track_volume(self->player, track_index, volume);
        str = *end == ',' ? end + 1 : end;
    }
    send_ok(self);
}

static void handle_set_volume(video_server *self, const char *argument) {
    double volume = 0.0;
    if (!parse_fraction(argument, &volume)) {
        send_error(self, "expected a value between 0 and 1");
        return;
    }
    if (!self->player) {
        send_error(self, "not playing");
        return;
    }
    player_set_volume(self->player, volume);
    send_ok(self);
}

static bool parse_play_ranges(const char *str, player_range *ranges, int max_ranges, int *num_ranges) {
    *num_ranges = 0;
    while (*str != '\0') {
        if (*num_ranges == max_ranges)
            return false;

        char *end = NULL;
        double start_seconds = 0.0;
        if (!parse_number_prefix(str, &end, 0.0, MAX_PLAY_RANGE_SECONDS, &start_seconds) || *end != '-')
            return false;

        str = end + 1;
        double end_seconds = 0.0;
        if (!parse_number_prefix(str, &end, 0.0, MAX_PLAY_RANGE_SECONDS, &end_seconds) || (*end != ';' && *end != '\0'))
            return false;

        ranges[(*num_ranges)++] = (player_range){ start_seconds, end_seconds };
        str = *end == ';' ? end + 1 : end;
    }
    return true;
}

static void handle_get_sections_size(video_server *self, const char *argument) {
    player_range ranges[MAX_PLAY_RANGES];
    int num_ranges = 0;
    if (!parse_play_ranges(argument, ranges, MAX_PLAY_RANGES, &num_ranges)) {
        send_error(self, "expected <start>-<end> ranges in seconds separated by ';'");
        return;
    }
    if (!self->player) {
        send_error(self, "not playing");
        return;
    }
    if (!self->media.size_opened)
        self->media.size_opened = media_size_open(&self->media.size, self->media.filepath);
    if (!self->media.size_opened) {
        send_error(self, "failed to open the media to measure it");
        return;
    }

    const int64_t size = media_size_of_ranges(&self->media.size, ranges, num_ranges);
    if (size < 0) {
        send_error(self, "the size of the sections is unknown");
        return;
    }

    char response[64];
    snprintf(response, sizeof(response), "ok %" PRId64 "\n", size);
    ipc_send(&self->ipc, response, -1);
}

static void handle_set_play_ranges(video_server *self, const char *argument) {
    player_range ranges[MAX_PLAY_RANGES];
    int num_ranges = 0;
    if (!parse_play_ranges(argument, ranges, MAX_PLAY_RANGES, &num_ranges)) {
        send_error(self, "expected <start>-<end> ranges in seconds separated by ';'");
        return;
    }
    if (!self->player) {
        send_error(self, "not playing");
        return;
    }
    if (!player_set_play_ranges(self->player, ranges, num_ranges)) {
        send_error(self, "invalid play ranges");
        return;
    }
    send_ok(self);
}

static const char *get_command_argument(const char *line, const char *command) {
    const size_t command_length = strlen(command);
    if (strncmp(line, command, command_length) != 0)
        return NULL;
    if (line[command_length] == '\0')
        return line + command_length;
    if (line[command_length] == ' ')
        return line + command_length + 1;
    return NULL;
}

static void handle_command(video_server *self, const char *line) {
    const char *argument = NULL;
    if ((argument = get_command_argument(line, "play")))
        handle_play(self, argument);
    else if ((argument = get_command_argument(line, "stop")))
        handle_stop(self, argument);
    else if ((argument = get_command_argument(line, "set_paused")))
        handle_player_bool_command(self, argument, player_set_paused);
    else if ((argument = get_command_argument(line, "set_muted")))
        handle_player_bool_command(self, argument, player_set_muted);
    else if ((argument = get_command_argument(line, "set_volume")))
        handle_set_volume(self, argument);
    else if ((argument = get_command_argument(line, "set_play_ranges")))
        handle_set_play_ranges(self, argument);
    else if ((argument = get_command_argument(line, "get_sections_size")))
        handle_get_sections_size(self, argument);
    else if ((argument = get_command_argument(line, "get_audio_tracks")))
        handle_get_audio_tracks(self, argument);
    else if ((argument = get_command_argument(line, "set_audio_tracks")))
        handle_set_audio_tracks(self, argument);
    else if ((argument = get_command_argument(line, "set_audio_track_volumes")))
        handle_set_audio_track_volumes(self, argument);
    else if ((argument = get_command_argument(line, "seek")))
        handle_seek(self, argument, PLAYER_SEEK_EXACT);
    else if ((argument = get_command_argument(line, "seek_fast")))
        handle_seek(self, argument, PLAYER_SEEK_FAST);
    else if ((argument = get_command_argument(line, "seek_relative")))
        handle_seek_relative(self, argument, player_seek_relative);
    else if ((argument = get_command_argument(line, "seek_relative_keyframe")))
        handle_seek_relative(self, argument, player_seek_relative_keyframe);
    else if ((argument = get_command_argument(line, "step_frames")))
        handle_step_frames(self, argument);
    else
        send_error(self, "unknown command");
}

static bool process_received_commands(video_server *self) {
    if (!ipc_receive(&self->ipc))
        return false;

    char line[IPC_MAX_LINE_LENGTH];
    for (;;) {
        const ipc_line_status status = ipc_pop_line(&self->ipc, line, sizeof(line));
        if (status == IPC_LINE_NOT_AVAILABLE)
            return true;

        if (status == IPC_LINE_TOO_LONG)
            send_error(self, "command too long");
        else
            handle_command(self, line);
    }
}

static bool wait_for_input(ipc_socket_t fd, const uint64_t *timeout_us) {
#ifdef _WIN32
    WSAPOLLFD poll_fd = { .fd = fd, .events = POLLRDNORM, .revents = 0 };
    const int timeout_ms = timeout_us ? (int)((*timeout_us + 999) / 1000) : -1;
    const int result = WSAPoll(&poll_fd, 1, timeout_ms);
    if (result == SOCKET_ERROR) {
        Sleep(1);
        return false;
    }
    return result > 0;
#else
    struct pollfd poll_fd = { .fd = fd, .events = POLLIN };
    struct timespec timeout;
    if (timeout_us) {
        timeout.tv_sec = (time_t)(*timeout_us / 1000000);
        timeout.tv_nsec = (long)(*timeout_us % 1000000) * 1000;
    }
    return ppoll(&poll_fd, 1, timeout_us ? &timeout : NULL, NULL) > 0;
#endif
}

static uint64_t send_playback_progress_event_when_due(video_server *self) {
    const uint64_t now_us = monotonic_us();
    if (now_us >= self->next_playback_progress_event_us) {
        send_playback_progress_event(self);
        self->next_playback_progress_event_us = now_us + PLAYBACK_PROGRESS_EVENT_INTERVAL_US;
    }
    return self->next_playback_progress_event_us - now_us;
}

static uint64_t update_player(video_server *self) {
#ifdef _WIN32
    const render_target target = {
        .framebuffer = 0,
        .width = self->output.width,
        .height = self->output.height,
        .header = (SourisSharedVideoHeader*)self->output.base,
    };
#else
    const render_target target = {
        .framebuffer = self->output.framebuffer,
        .width = self->output.width,
        .height = self->output.height,
    };
#endif
    uint64_t next_player_update_in_us = 0;
    player_update(self->player, &target, &next_player_update_in_us);

    const uint64_t next_event_in_us = send_playback_progress_event_when_due(self);
    return next_player_update_in_us < next_event_in_us ? next_player_update_in_us : next_event_in_us;
}

static void run(video_server *self) {
    for (;;) {
        uint64_t next_update_in_us = 0;
        if (self->player)
            next_update_in_us = update_player(self);

        const bool has_input = wait_for_input(self->ipc.socket_fd, self->player ? &next_update_in_us : NULL);
        if (has_input && !process_received_commands(self))
            return;
    }
}

int main(int argc, char **argv) {
    setlocale(LC_ALL, "C");

#ifdef _WIN32
    if (argc < 2) {
        fprintf(stderr, "usage: %s <socket-path> [gpu-device-path]\n", argv[0]);
        return 1;
    }

    WSADATA wsa_data;
    if (WSAStartup(MAKEWORD(2, 2), &wsa_data) != 0) {
        fprintf(stderr, "failed to initialize winsock\n");
        return 1;
    }

    set_environment_variables();
    install_cuda_no_stable_perf_limit("gsr-video-player");

    const ipc_socket_t socket_fd = connect_socket_path(argv[1]);
    if (socket_fd == INVALID_SOCKET) {
        fprintf(stderr, "failed to connect to %s, error: %d\n", argv[1], WSAGetLastError());
        WSACleanup();
        return 1;
    }

    video_server server = {0};
    ipc_init(&server.ipc, socket_fd);

    run(&server);

    stop_player(&server);
    shared_texture_deinit(&server.output);
    WSACleanup();
    return 0;
#else
    if (argc != 3) {
        fprintf(stderr, "usage: %s <socket-fd> <gpu-device-path>\n", argv[0]);
        return 1;
    }

    set_environment_variables();
    install_cuda_no_stable_perf_limit("gsr-video-player");

    int socket_fd = -1;
    if (!parse_fd(argv[1], &socket_fd)) {
        fprintf(stderr, "invalid socket fd: %s\n", argv[1]);
        return 1;
    }

    video_server server = {0};
    ipc_init(&server.ipc, socket_fd);
    if (!gpu_device_init(&server.gpu, argv[2]))
        return 1;
    if (!egl_context_init(&server.egl, &server.gpu))
        return 1;

    run(&server);

    stop_player(&server);
    shared_texture_deinit(&server.output);
    egl_context_deinit(&server.egl);
    return 0;
#endif
}
