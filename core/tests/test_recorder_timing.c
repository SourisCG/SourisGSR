/* Headless tests for the pure recorder frame pacing math and CFR timeline.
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

static void test_behind_encodes_every_slot(void) {
    /* 10 frame times have passed but nothing was encoded yet. */
    gsr_frame_pacing_result r = gsr_frame_pacing_compute(10.0 / 60.0, 0.0, 60.0, 0, false, false);
    CHECK(r.behind);
    CHECK(r.missed_frames == 10);
    CHECK(r.frames_to_encode == 10);
    CHECK(r.frames_to_skip == 0);
    /* Bound the delay so a behind recorder yields but does not stall. */
    CHECK(r.delay_seconds >= 0.0005);
    CHECK(r.delay_seconds <= 0.005);

    /* A pathological 10 second stall must still emit every slot. */
    r = gsr_frame_pacing_compute(10.0, 0.0, 60.0, 0, false, false);
    CHECK(r.behind);
    CHECK(r.missed_frames == 600);
    CHECK(r.frames_to_encode == 600);
    CHECK(r.frames_to_skip == 0);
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

/* Feed 10 seconds of wall-clock capture ticks at |capture_hz| through the
   pacing math and the CFR timeline. The output must always cover PTS
   0..(60*10-1) exactly once, even when the capture tick is slower than 60 Hz. */
static void test_cfr_timeline_tick_rate(double capture_hz) {
    const double target_fps = 60.0;
    const int total_frames = 600; /* 10 s */
    gsr_cfr_timeline timeline;
    gsr_cfr_timeline_init(&timeline);

    int64_t pts_counter = 0;
    const int ticks = (int)(capture_hz * 10.0);
    for (int tick = 0; tick <= ticks; ++tick) {
        const double now = (double)tick / capture_hz;
        gsr_frame_pacing_result r = gsr_frame_pacing_compute(now, 0.0, target_fps, pts_counter, false, false);
        if (r.missed_frames < 1)
            continue;

        CHECK(r.frames_to_encode == r.missed_frames);
        CHECK(r.frames_to_skip == 0);
        const int64_t gap = gsr_cfr_timeline_plan(&timeline, pts_counter, r.frames_to_encode);
        CHECK(gap == 0); /* no queue drop: every PTS comes from a capture tick */
        pts_counter += r.frames_to_encode;
    }

    CHECK(pts_counter == total_frames);
    CHECK(timeline.next_pts == total_frames);
}

static void test_cfr_bursts(void) {
    const int64_t bursts[] = {2, 6, 1, 4, 3, 5, 2, 2};
    gsr_cfr_timeline timeline;
    gsr_cfr_timeline_init(&timeline);

    int64_t pts_counter = 0;
    for (size_t i = 0; i < sizeof(bursts) / sizeof(bursts[0]); ++i) {
        const int64_t count = bursts[i];
        const double now = (double)(pts_counter + count) / 60.0;
        gsr_frame_pacing_result r = gsr_frame_pacing_compute(now, 0.0, 60.0, pts_counter, false, false);
        CHECK(r.missed_frames == count);
        CHECK(r.frames_to_encode == count);
        CHECK(gsr_cfr_timeline_plan(&timeline, pts_counter, count) == 0);
        pts_counter += count;
    }
    CHECK(timeline.next_pts == pts_counter);
}

static void test_cfr_half_second_stall(void) {
    gsr_cfr_timeline timeline;
    gsr_cfr_timeline_init(&timeline);

    /* First frame at PTS 0. */
    CHECK(gsr_cfr_timeline_plan(&timeline, 0, 1) == 0);
    CHECK(timeline.next_pts == 1);

    /* 0.5 s later the recorder owes 30 frames (1 already emitted). */
    gsr_frame_pacing_result r = gsr_frame_pacing_compute(0.5, 0.0, 60.0, 1, false, false);
    CHECK(r.missed_frames == 29);
    CHECK(r.frames_to_encode == 29);
    CHECK(r.frames_to_skip == 0);
    CHECK(gsr_cfr_timeline_plan(&timeline, 1, 29) == 0);
    CHECK(timeline.next_pts == 30);
}

static void test_cfr_duplicate_classification(void) {
    /* New content with catch-up slots duplicates only the extra slots. */
    CHECK(gsr_cfr_emitted_duplicates(1, false) == 0);
    CHECK(gsr_cfr_emitted_duplicates(4, false) == 3);
    /* A no-damage tick repeats the previous frame, including its first one. */
    CHECK(gsr_cfr_emitted_duplicates(1, true) == 1);
    CHECK(gsr_cfr_emitted_duplicates(3, true) == 3);
    CHECK(gsr_cfr_emitted_duplicates(0, true) == 0);

    /* 60 CFR ticks from a 45 fps damage source: 15 repeated-content ticks. */
    int64_t duplicates = 0;
    for (int tick = 0; tick < 60; ++tick)
        duplicates += gsr_cfr_emitted_duplicates(1, tick >= 45);
    CHECK(duplicates == 15);
}

static void test_cfr_queue_drop_fills_gap(void) {
    gsr_cfr_timeline timeline;
    gsr_cfr_timeline_init(&timeline);

    CHECK(gsr_cfr_timeline_plan(&timeline, 0, 1) == 0);
    /* Simulate the bounded queue dropping PTS 1..4. The encoder must emit
       four duplicates before the next real frame at PTS 5. */
    CHECK(gsr_cfr_timeline_plan(&timeline, 5, 1) == 4);
    CHECK(timeline.next_pts == 6);
    CHECK(gsr_cfr_timeline_plan(&timeline, 6, 1) == 0);
    CHECK(timeline.next_pts == 7);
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
    test_behind_encodes_every_slot();
    printf("behind / 10 s stall encodes every slot: OK\n");
    test_content_mode_behind_does_not_duplicate();
    printf("content mode behind: OK\n");
    test_pause();
    printf("pause: OK\n");
    test_clock_reset_and_invalid();
    printf("clock reset / invalid fps: OK\n");
    test_cfr_timeline_tick_rate(45.0);
    printf("CFR timeline 45 Hz capture -> 60 fps contiguous: OK\n");
    test_cfr_timeline_tick_rate(50.0);
    printf("CFR timeline 50 Hz capture -> 60 fps contiguous: OK\n");
    test_cfr_timeline_tick_rate(60.0);
    printf("CFR timeline 60 Hz capture -> 60 fps contiguous: OK\n");
    test_cfr_bursts();
    printf("CFR 2-6 frame bursts: OK\n");
    test_cfr_half_second_stall();
    printf("CFR 0.5 s stall duplicates without a hole: OK\n");
    test_cfr_queue_drop_fills_gap();
    printf("CFR queue drop gap fill: OK\n");
    test_cfr_duplicate_classification();
    printf("CFR duplicate classification (45 fps source -> 60 fps): OK\n");
    printf("=== ALL FRAME PACING TESTS PASSED ===\n");
    return 0;
}
