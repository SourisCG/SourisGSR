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

typedef struct {
    /* Seconds until the next frame should be captured. Always > 0 when the
       caller should sleep, and never larger than one frame interval. */
    double delay_seconds;
    /* Number of frame boundaries that have passed since |start_time|. */
    int64_t frames_elapsed;
    /* frames_elapsed - video_pts_counter, clamped to >= 0. */
    int64_t missed_frames;
    /* How many frames to encode now for constant frame rate. CFR emits every
       missed slot as a duplicate; the value is never capped because skipping
       would leave a permanent hole in the timeline. */
    int64_t frames_to_encode;
    /* Always 0. Kept for source compatibility with older callers/tests; the
       CFR timeline must never skip PTS slots. */
    int64_t frames_to_skip;
    /* True when the encoder is behind the wall clock. */
    bool behind;
    bool paused;
} gsr_frame_pacing_result;

/* |now| and |start_time| are monotonic seconds. |video_pts_counter| is the
   number of frames already emitted. |content_mode| is -fm content, where
   duplicated frames are not emitted. */
gsr_frame_pacing_result gsr_frame_pacing_compute(double now, double start_time,
                                                 double fps, int64_t video_pts_counter,
                                                 bool paused, bool content_mode);

/* Tracks the continuous CFR PTS timeline. Even if the frame queue has to drop
   an entry under extreme backpressure, the encoder fills the gap with copies
   of the previous frame before encoding the next real frame. */
typedef struct {
    int64_t next_pts;
    int64_t last_pts;
    bool has_frame;
} gsr_cfr_timeline;

void gsr_cfr_timeline_init(gsr_cfr_timeline *timeline);

/* Plans |frame_count| frames starting at |frame_pts| and returns the number of
   gap-fill duplicates the caller must emit before the first real frame. The
   returned duplicate PTS range is [old next_pts, frame_pts). */
int64_t gsr_cfr_timeline_plan(gsr_cfr_timeline *timeline, int64_t frame_pts, int64_t frame_count);

/* Number of frames in one CFR entry that repeat previously emitted content.
   |source_repeated| is true when the capture tick had no new damaged frame, so
   even the first frame is a duplicate. A new frame with catch-up slots only
   counts the extra slots. */
int64_t gsr_cfr_emitted_duplicates(int64_t frame_count, bool source_repeated);

#ifdef __cplusplus
}
#endif

#endif /* GSR_FRAME_PACING_H */
