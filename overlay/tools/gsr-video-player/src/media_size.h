#ifndef GSR_VIDEO_PLAYER_MEDIA_SIZE_H
#define GSR_VIDEO_PLAYER_MEDIA_SIZE_H

#include "player.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct AVFormatContext AVFormatContext;

typedef struct {
    AVFormatContext *format_ctx;
    int stream_index;
    int64_t file_size;
    int64_t start_time_us;
    int64_t duration_us;
} media_size;

bool media_size_open(media_size *self, const char *filepath);
void media_size_close(media_size *self);
int64_t media_size_of_ranges(const media_size *self, const player_range *ranges, int num_ranges);

#endif
