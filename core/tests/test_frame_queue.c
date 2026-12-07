/* Bounded capture->encoder frame queue tests.
   Includes a fake capture/encoder pair with a slow consumer to prove that a
   stalled encoder never blocks capture, the queue stays bounded, and the CFR
   timeline never develops a PTS hole. */
#include "../include/recorder/frame_queue.h"
#include "../include/recorder/frame_pacing.h"

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>

static void check_failed(const char *expression, const char *file, int line) {
    fprintf(stderr, "CHECK failed: %s (%s:%d)\n", expression, file, line);
    abort();
}

#define CHECK(...) do { if (!(__VA_ARGS__)) check_failed(#__VA_ARGS__, __FILE__, __LINE__); } while (0)

static AVFrame *make_source_frame(void) {
    AVFrame *frame = av_frame_alloc();
    CHECK(frame != NULL);
    frame->format = AV_PIX_FMT_NV12;
    frame->width = 64;
    frame->height = 64;
    CHECK(av_frame_get_buffer(frame, 32) >= 0);
    return frame;
}

static void test_bounded_queue_drop_oldest(void) {
    gsr_frame_queue *queue = gsr_frame_queue_create(4);
    CHECK(queue != NULL);
    CHECK(gsr_frame_queue_capacity(queue) == 4);
    AVFrame *src = make_source_frame();

    for (int i = 0; i < 4; ++i)
        CHECK(gsr_frame_queue_push(queue, src, i, 0, false, false, true));
    CHECK(gsr_frame_queue_depth(queue) == 4);
    CHECK(gsr_frame_queue_dropped(queue) == 0);

    /* Full: drop the oldest (PTS 0) and accept PTS 4. */
    CHECK(!gsr_frame_queue_push(queue, src, 4, 0, false, false, true));
    CHECK(gsr_frame_queue_depth(queue) == 4);
    CHECK(gsr_frame_queue_dropped(queue) == 1);

    for (int i = 0; i < 4; ++i) {
        gsr_queued_frame item;
        CHECK(gsr_frame_queue_pop(queue, &item, 0));
        CHECK(item.pts == i + 1); /* 0 was dropped */
        CHECK(item.frame != NULL);
        gsr_frame_queue_release(queue, &item);
    }
    CHECK(gsr_frame_queue_depth(queue) == 0);

    /* Shutdown rejects pushes, but the queue can still be drained. */
    gsr_frame_queue_shutdown(queue);
    CHECK(!gsr_frame_queue_push(queue, src, 5, 0, false, false, true));
    gsr_queued_frame item;
    CHECK(!gsr_frame_queue_pop(queue, &item, 0));

    gsr_frame_queue_destroy(queue);
    av_frame_free(&src);
}

static void test_shutdown_drain(void) {
    gsr_frame_queue *queue = gsr_frame_queue_create(3);
    CHECK(queue != NULL);
    AVFrame *src = make_source_frame();

    for (int i = 0; i < 3; ++i)
        CHECK(gsr_frame_queue_push(queue, src, i, 0, false, false, true));
    gsr_frame_queue_shutdown(queue);
    CHECK(gsr_frame_queue_is_shutdown(queue));

    for (int i = 0; i < 3; ++i) {
        gsr_queued_frame item;
        CHECK(gsr_frame_queue_pop(queue, &item, 0));
        CHECK(item.pts == i);
        gsr_frame_queue_release(queue, &item);
    }
    gsr_queued_frame item;
    CHECK(!gsr_frame_queue_pop(queue, &item, 0));

    gsr_frame_queue_destroy(queue);
    av_frame_free(&src);
}

typedef struct {
    gsr_frame_queue *queue;
    int frames;
    double interval;
    int consumer_sleep_ms;
    atomic_int producer_done;
    double max_push_ms;
    size_t max_depth;
    int errors;
} stall_ctx;

static void *stall_producer(void *userdata) {
    stall_ctx *ctx = (stall_ctx*)userdata;
    AVFrame *src = make_source_frame();
    for (int i = 0; i < ctx->frames; ++i) {
        const double start = platform_clock_get_monotonic_seconds();
        gsr_frame_queue_push(ctx->queue, src, i, 0, false, false, true);
        const double elapsed_ms = (platform_clock_get_monotonic_seconds() - start) * 1000.0;
        if (elapsed_ms > ctx->max_push_ms)
            ctx->max_push_ms = elapsed_ms;
        const size_t depth = gsr_frame_queue_depth(ctx->queue);
        if (depth > ctx->max_depth)
            ctx->max_depth = depth;
        platform_sleep_seconds(ctx->interval);
    }
    atomic_store(&ctx->producer_done, 1);
    av_frame_free(&src);
    return NULL;
}

static void *stall_consumer(void *userdata) {
    stall_ctx *ctx = (stall_ctx*)userdata;
    gsr_cfr_timeline timeline;
    gsr_cfr_timeline_init(&timeline);
    int64_t expected = 0;

    for (;;) {
        gsr_queued_frame item;
        if (!gsr_frame_queue_pop(ctx->queue, &item, 50)) {
            if (atomic_load(&ctx->producer_done) && gsr_frame_queue_depth(ctx->queue) == 0)
                break;
            continue;
        }

        /* Fake encoder work: NVENC/disk stall. */
        platform_sleep_seconds((double)ctx->consumer_sleep_ms / 1000.0);

        const int64_t count = item.duplicates + 1;
        const int64_t gap = gsr_cfr_timeline_plan(&timeline, item.pts, count);
        if (gap != item.pts - expected)
            ++ctx->errors;
        expected += gap + count;
        if (expected != item.pts + count)
            ++ctx->errors;

        gsr_frame_queue_release(ctx->queue, &item);
    }

    if (timeline.next_pts != expected || expected != ctx->frames)
        ++ctx->errors;
    return NULL;
}

static void test_encoder_stall(int consumer_sleep_ms, bool expect_drops) {
    stall_ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.frames = 120; /* 2 s at 60 Hz */
    ctx.interval = 1.0 / 60.0;
    ctx.consumer_sleep_ms = consumer_sleep_ms;
    ctx.queue = gsr_frame_queue_create(8);
    CHECK(ctx.queue != NULL);
    atomic_init(&ctx.producer_done, 0);

    platform_thread_t producer_thread;
    platform_thread_t consumer_thread;
    CHECK(platform_thread_create(&producer_thread, stall_producer, &ctx));
    CHECK(platform_thread_create(&consumer_thread, stall_consumer, &ctx));
    platform_thread_join(producer_thread, NULL);
    platform_thread_join(consumer_thread, NULL);

    /* Capture must never block on the fake 5/20/40 ms encoder. 20 ms is a
       generous bound for a non-blocking enqueue even on loaded CI. */
    CHECK(ctx.max_push_ms < 20.0);
    CHECK(ctx.max_depth <= gsr_frame_queue_capacity(ctx.queue));
    CHECK(ctx.errors == 0);
    if (expect_drops)
        CHECK(gsr_frame_queue_dropped(ctx.queue) > 0);
    else
        CHECK(gsr_frame_queue_dropped(ctx.queue) == 0);

    gsr_frame_queue_destroy(ctx.queue);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("=== SOURIS FRAME QUEUE TESTS ===\n");

    test_bounded_queue_drop_oldest();
    printf("bounded queue, drop-oldest and pool reuse: OK\n");
    test_shutdown_drain();
    printf("shutdown drains queued frames then rejects pushes: OK\n");
    test_encoder_stall(5, false);
    printf("encoder stall 5 ms: capture non-blocking, no drops: OK\n");
    test_encoder_stall(20, true);
    printf("encoder stall 20 ms: bounded queue, drops, contiguous PTS: OK\n");
    test_encoder_stall(40, true);
    printf("encoder stall 40 ms: bounded queue, drops, contiguous PTS: OK\n");

    printf("=== ALL FRAME QUEUE TESTS PASSED ===\n");
    return 0;
}
