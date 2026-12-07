/* Headless tests for the bounded writer queue. No GPU/disk required. */
#include "../include/encoder/packet_queue.h"
#include <libavcodec/packet.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

#ifndef NDEBUG
#else
#undef NDEBUG
#endif

static AVPacket *make_packet(int size, int64_t pts) {
    AVPacket *packet = av_packet_alloc();
    assert(packet);
    assert(av_new_packet(packet, size) == 0);
    memset(packet->data, (int)(pts & 0xff), (size_t)size);
    packet->pts = pts;
    packet->dts = pts;
    packet->stream_index = 0;
    return packet;
}

static void test_fifo_clone_and_timestamps(void) {
    gsr_packet_queue *queue = gsr_packet_queue_create(8, 0);
    assert(queue);

    AVPacket *packet = make_packet(100, 1);
    assert(gsr_packet_queue_push(queue, packet, NULL, 3, 10, 9, 4, 3, 4, 0));
    av_packet_free(&packet);

    assert(gsr_packet_queue_depth(queue) == 1);
    assert(gsr_packet_queue_bytes(queue) == 100);

    gsr_queued_packet out;
    assert(gsr_packet_queue_pop(queue, &out, 10));
    assert(out.stream_index == 3);
    assert(out.raw_pts == 10 && out.raw_dts == 9);
    assert(out.normalized_pts == 4 && out.normalized_dts == 3);
    assert(out.packet && out.packet->size == 100 && out.packet->pts == 1);
    av_packet_free(&out.packet);

    assert(!gsr_packet_queue_pop(queue, &out, 1));
    gsr_packet_queue_destroy(queue);
}

static void test_bounded_backpressure_drops_oldest(void) {
    gsr_packet_queue *queue = gsr_packet_queue_create(2, 0);

    for (int i = 0; i < 2; ++i) {
        AVPacket *packet = make_packet(10, i);
        assert(gsr_packet_queue_push(queue, packet, NULL, 0, i, i, i, i, i, 0));
        av_packet_free(&packet);
    }

    /* Third push overflows: the oldest packet is dropped instead of blocking
       capture. */
    AVPacket *packet = make_packet(10, 2);
    assert(!gsr_packet_queue_push(queue, packet, NULL, 0, 2, 2, 2, 2, 2, 0));
    av_packet_free(&packet);
    assert(gsr_packet_queue_dropped(queue) == 1);
    assert(gsr_packet_queue_depth(queue) == 2);

    gsr_queued_packet out;
    assert(gsr_packet_queue_pop(queue, &out, 0));
    assert(out.raw_pts == 1); /* packet 0 was dropped */
    av_packet_free(&out.packet);
    assert(gsr_packet_queue_pop(queue, &out, 0));
    assert(out.raw_pts == 2);
    av_packet_free(&out.packet);

    gsr_packet_queue_destroy(queue);
}

typedef struct {
    gsr_packet_queue *queue;
    int consumed;
} consumer_arg;

static void *consumer_thread(void *userdata) {
    consumer_arg *arg = (consumer_arg*)userdata;
    for (;;) {
        gsr_queued_packet out;
        if (!gsr_packet_queue_pop(arg->queue, &out, 100))
            break;
        assert(out.packet);
        av_packet_free(&out.packet);
        ++arg->consumed;
    }
    return NULL;
}

static void test_flush_and_shutdown(void) {
    gsr_packet_queue *queue = gsr_packet_queue_create(64, 1024 * 1024);
    consumer_arg arg = { queue, 0 };

    platform_thread_t thread;
    assert(platform_thread_create(&thread, consumer_thread, &arg));

    for (int i = 0; i < 100; ++i) {
        AVPacket *packet = make_packet(64, i);
        gsr_packet_queue_push(queue, packet, NULL, 0, i, i, i, i, i, 10);
        av_packet_free(&packet);
    }

    /* Drain before a trailer is written. */
    assert(gsr_packet_queue_flush(queue, 5000));

    gsr_packet_queue_shutdown(queue);
    assert(platform_thread_join(thread, NULL));
    assert(arg.consumed > 0);

    gsr_queued_packet out;
    while (gsr_packet_queue_pop(queue, &out, 0)) {
        av_packet_free(&out.packet);
        ++arg.consumed;
    }
    gsr_packet_queue_destroy(queue);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("=== SOURIS PACKET QUEUE TESTS ===\n");
    test_fifo_clone_and_timestamps();
    printf("FIFO ordering / clone / timestamps: OK\n");
    test_bounded_backpressure_drops_oldest();
    printf("bounded backpressure drops oldest: OK\n");
    test_flush_and_shutdown();
    printf("flush + shutdown drain: OK\n");
    printf("=== ALL PACKET QUEUE TESTS PASSED ===\n");
    return 0;
}
