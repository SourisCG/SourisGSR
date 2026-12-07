/* SourisGSR — pure frame pacing math.
   Copyright (C) 2026 SourisGSR Contributors
   License: GPL-3.0-only

   The recorder used to call av_usleep() with a rounded millisecond value and
   occasionally busy-spun when it fell behind. Scheduling the delay from the
   frame clock is easy to get wrong, so the math lives here where it can be
   tested at 60/144/240 Hz without a capture device. */

#ifndef GSR_FRAME_PACING_H
#define GSR_FRAME_PACING_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Never encode more than this many duplicated frames after a stall. Doing so
   creates a feedback loop where encoding the backlog makes the next frame
   later, which grows the backlog further. */
#define GSR_FRAME_PACING_MAX_CATCHUP 2

typedef struct {
    /* Seconds until the next frame should be captured. Always > 0 when the
       caller should sleep, and never larger than one frame interval. */
    double delay_seconds;
    /* Number of frame boundaries that have passed since |start_time|. */
    int64_t frames_elapsed;
    /* frames_elapsed - video_pts_counter, clamped to >= 0. */
    int64_t missed_frames;
    /* How many frames to encode now for constant frame rate. Capped at
       GSR_FRAME_PACING_MAX_CATCHUP. */
    int64_t frames_to_encode;
    /* Frames that are too old to encode; pts is advanced past them. */
    int64_t frames_to_skip;
    /* True when the encoder is behind the wall clock. */
    bool behind;
    bool paused;
} gsr_frame_pacing_result;

/* |now| and |start_time| are monotonic seconds. |video_pts_counter| is the
   number of frames already encoded. |content_mode| is -fm content, where
   duplicated frames are not emitted. */
gsr_frame_pacing_result gsr_frame_pacing_compute(double now, double start_time,
                                                 double fps, int64_t video_pts_counter,
                                                 bool paused, bool content_mode);

#ifdef __cplusplus
}
#endif

#endif /* GSR_FRAME_PACING_H */
