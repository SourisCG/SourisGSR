/* Headless tests for the pure recorder frame pacing math.
   CHECK evaluates in release builds too; assert would disappear with MSVC. */
#include "../include/recorder/frame_pacing.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static void check_failed(const char *expression, const char *file, int line) {
    fprintf(stderr, "CHECK failed: %s (%s:%d)\n", expression, file, line);
    abort();
}

#define CHECK(...) do { if (!(__VA_ARGS__)) check_failed(#__VA_ARGS__, __FILE__, __LINE__); } while (0)

static bool near(double a, double b, double eps) {
    return fabs(a - b) <= eps;
}

static void test_nominal_fps(double fps) {
    const double interval = 1.0 / fps;
    for (int frame = 0; frame < 900; ++frame) {
        const double now = frame * interval;
        gsr_frame_pacing_result r = gsr_frame_pacing_compute(now, 0.0, fps, frame, false, false);
        CHECK(!r.behind);
        CHECK(r.frames_elapsed == frame);
        CHECK(r.missed_frames == 0);
        CHECK(near(r.delay_seconds, interval, 1e-6));
        CHECK(r.frames_to_encode == 1);
    }

    /* Half-way through a frame the delay shrinks by half. */
    gsr_frame_pacing_result r = gsr_frame_pacing_compute(interval * 0.5, 0.0, fps, 0, false, false);
    CHECK(near(r.delay_seconds, interval * 0.5, 1e-6));
}

static void test_behind_catchup_cap(void) {
    /* 10 frame times have passed but nothing was encoded yet. */
    gsr_frame_pacing_result r = gsr_frame_pacing_compute(10.0 / 60.0, 0.0, 60.0, 0, false, false);
    CHECK(r.behind);
    CHECK(r.missed_frames == 10);
    CHECK(r.frames_to_encode == GSR_FRAME_PACING_MAX_CATCHUP);
    CHECK(r.frames_to_skip == 10 - GSR_FRAME_PACING_MAX_CATCHUP);
    /* Bound the delay so a behind recorder yields but does not stall. */
    CHECK(r.delay_seconds >= 0.0005);
    CHECK(r.delay_seconds <= 0.005);
}

static void test_content_mode_behind_does_not_duplicate(void) {
    gsr_frame_pacing_result r = gsr_frame_pacing_compute(10.0 / 60.0, 0.0, 60.0, 0, false, true);
    CHECK(r.behind);
    CHECK(r.frames_to_encode == 0);
    CHECK(r.frames_to_skip == 0);
    CHECK(r.delay_seconds > 0.0);
    CHECK(r.delay_seconds <= 0.005);
}

static void test_pause(void) {
    gsr_frame_pacing_result r = gsr_frame_pacing_compute(1.0, 0.0, 60.0, 60, true, false);
    CHECK(r.paused);
    CHECK(!r.behind);
    CHECK(near(r.delay_seconds, 0.020, 1e-9));
    CHECK(r.frames_to_encode == 0);
}

static void test_clock_reset_and_invalid(void) {
    /* A recording clock can briefly run backwards after a pause/unpause. */
    gsr_frame_pacing_result r = gsr_frame_pacing_compute(0.5, 1.0, 60.0, 0, false, false);
    CHECK(!r.behind);
    CHECK(near(r.delay_seconds, 1.0 / 60.0, 1e-9));

    /* fps <= 0 falls back to 60 Hz instead of dividing by zero. */
    r = gsr_frame_pacing_compute(0.0, 0.0, 0.0, 0, false, false);
    CHECK(near(r.delay_seconds, 1.0 / 60.0, 1e-9));
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("=== SOURIS FRAME PACING TESTS ===\n");
    test_nominal_fps(60.0);
    printf("60 fps pacing: OK\n");
    test_nominal_fps(144.0);
    printf("144 fps pacing: OK\n");
    test_nominal_fps(240.0);
    printf("240 fps pacing: OK\n");
    test_behind_catchup_cap();
    printf("behind / catch-up cap: OK\n");
    test_content_mode_behind_does_not_duplicate();
    printf("content mode behind: OK\n");
    test_pause();
    printf("pause: OK\n");
    test_clock_reset_and_invalid();
    printf("clock reset / invalid fps: OK\n");
    printf("=== ALL FRAME PACING TESTS PASSED ===\n");
    return 0;
}
