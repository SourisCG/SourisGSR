#ifndef GSR_PLAYER_H
#define GSR_PLAYER_H

#ifdef _WIN32
#include "gpu_device.h"
#include "shared_texture.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    unsigned int framebuffer;
    int width;
    int height;
    SourisSharedVideoHeader *header;
} render_target;

#else

#include "egl_context.h"
#include "gpu_device.h"
#include "renderer.h"

#include <stdbool.h>
#include <stdint.h>

#endif

typedef struct player player;

typedef struct {
    double start_seconds;
    double end_seconds;
} player_range;

player* player_create(const char *filepath, const gpu_device *gpu, egl_context *egl, const char **error);
void player_destroy(player *self);

void player_update(player *self, const render_target *target, uint64_t *next_update_in_us);
void player_get_video_size(const player *self, int *width, int *height);
double player_get_duration_seconds(const player *self);
double player_get_position_seconds(player *self);

typedef enum {
    PLAYER_SEEK_EXACT,
    PLAYER_SEEK_FAST,
    PLAYER_SEEK_KEYFRAME_BACKWARD,
    PLAYER_SEEK_KEYFRAME_FORWARD,
} player_seek_mode;

void player_seek_relative(player *self, double seconds);
void player_seek_relative_keyframe(player *self, double seconds);
bool player_seek_to_seconds(player *self, double seconds, player_seek_mode mode);
void player_step_frames(player *self, int num_frames);
void player_set_paused(player *self, bool paused);
bool player_is_paused(const player *self);
void player_set_muted(player *self, bool muted);
void player_set_volume(player *self, double volume);
int player_get_num_audio_tracks(const player *self);
int player_get_audio_track_stream_index(const player *self, int track_index);
const char *player_get_audio_track_title(const player *self, int track_index);
void player_set_audio_track_enabled(player *self, int track_index, bool enabled);
void player_set_audio_track_volume(player *self, int track_index, double volume);
bool player_set_play_ranges(player *self, const player_range *ranges, int num_ranges);

#endif
