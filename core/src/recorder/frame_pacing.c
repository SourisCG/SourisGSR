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
           yield before polling the capture again. */
        result.delay_seconds = content_mode
            ? GSR_PACING_CONTENT_BEHIND_DELAY_SECONDS
            : GSR_PACING_BEHIND_DELAY_SECONDS;

        if (!content_mode) {
            result.frames_to_encode = result.missed_frames;
            if (result.frames_to_encode > GSR_FRAME_PACING_MAX_CATCHUP)
                result.frames_to_encode = GSR_FRAME_PACING_MAX_CATCHUP;
            result.frames_to_skip = result.missed_frames - result.frames_to_encode;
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
