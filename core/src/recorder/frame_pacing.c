#include "../../include/recorder/frame_pacing.h"

#include <math.h>

#define GSR_PACING_PAUSED_DELAY_SECONDS 0.020
#define GSR_PACING_BEHIND_DELAY_SECONDS 0.001
#define GSR_PACING_CONTENT_BEHIND_DELAY_SECONDS 0.0028

gsr_frame_pacing_result gsr_frame_pacing_compute(double now, double start_time,
                                                 double fps, int64_t video_pts_counter,
                                                 bool paused, bool content_mode) {
    gsr_frame_pacing_result result;
    result.delay_seconds = 0.0;
    result.frames_elapsed = 0;
    result.missed_frames = 0;
    result.frames_to_encode = 0;
    result.frames_to_skip = 0;
    result.behind = false;
    result.paused = paused;

    if (!(fps > 0.0))
        fps = 60.0;

    const double interval = 1.0 / fps;
    const double elapsed = now - start_time;

    if (!(elapsed > 0.0)) {
        result.delay_seconds = interval;
        result.frames_to_encode = paused ? 0 : 1;
        return result;
    }

    result.frames_elapsed = (int64_t)floor(elapsed * fps + 1e-9);
    if (result.frames_elapsed < 0)
        result.frames_elapsed = 0;

    const int64_t missed = result.frames_elapsed - video_pts_counter;
    result.missed_frames = missed > 0 ? missed : 0;
    result.behind = missed > 0;

    if (paused) {
        result.delay_seconds = GSR_PACING_PAUSED_DELAY_SECONDS;
        return result;
    }

    if (result.behind) {
        /* Yield instead of busy-spinning, then let the caller catch up.
           Content mode never duplicates frames, so it only needs a short
           yield before polling the capture again. CFR emits every missed
           slot: a cap here would create permanent PTS holes. */
        result.delay_seconds = content_mode
            ? GSR_PACING_CONTENT_BEHIND_DELAY_SECONDS
            : GSR_PACING_BEHIND_DELAY_SECONDS;

        if (!content_mode) {
            result.frames_to_encode = result.missed_frames;
            result.frames_to_skip = 0;
        }
        return result;
    }

    double delay = ((double)(result.frames_elapsed + 1) / fps) - elapsed;
    if (delay > interval)
        delay = interval;
    if (delay < 0.0)
        delay = 0.0;
    result.delay_seconds = delay;
    result.frames_to_encode = 1;
    return result;
}

void gsr_cfr_timeline_init(gsr_cfr_timeline *timeline) {
    if (!timeline)
        return;
    timeline->next_pts = 0;
    timeline->last_pts = 0;
    timeline->has_frame = false;
}

int64_t gsr_cfr_timeline_plan(gsr_cfr_timeline *timeline, int64_t frame_pts, int64_t frame_count) {
    if (!timeline || frame_count <= 0)
        return 0;

    int64_t gap = 0;
    if (frame_pts > timeline->next_pts) {
        /* Without a previous frame we fill the initial gap with the first
           available frame, so the output still starts at PTS 0. */
        gap = frame_pts - timeline->next_pts;
    }

    timeline->next_pts = frame_pts + frame_count;
    timeline->last_pts = frame_pts + frame_count - 1;
    timeline->has_frame = true;
    return gap;
}

int64_t gsr_cfr_emitted_duplicates(int64_t frame_count, bool source_repeated) {
    if (frame_count <= 0)
        return 0;
    return source_repeated ? frame_count : frame_count - 1;
}
