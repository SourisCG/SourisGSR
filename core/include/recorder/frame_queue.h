/* SourisGSR - bounded GPU/AVFrame queue between capture and encoding.
   Copyright (C) 2026 SourisGSR Contributors
   License: GPL-3.0-only

   The capture thread only scales/copies a frame into an encoder-owned AVFrame
   and pushes a reference here. The encoder thread pops it and talks to
   avcodec/muxer/replay, so NVENC stalls, replay appends and disk backpressure
   never extend a capture tick. */

#ifndef GSR_FRAME_QUEUE_H
#define GSR_FRAME_QUEUE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../platform/platform.h"

typedef struct AVFrame AVFrame;

typedef struct {
    /* Owned by the consumer until gsr_frame_queue_release() is called. */
    AVFrame *frame;
    /* First presentation timestamp (in the encoder time base). */
    int64_t pts;
    /* Additional identical frames that must be emitted after |frame|.
       CFR catch-up uses this instead of dropping PTS slots. */
    int64_t duplicates;
    /* True when |frame| itself repeats the previously captured frame because
       the capture tick had no new damaged content. Used for duplicate metrics
       and to avoid miscounting static-scene CFR frames as new content. */
    bool repeated_content;
    bool force_iframe;
} gsr_queued_frame;

typedef struct gsr_frame_queue gsr_frame_queue;

/* The queue pre-allocates capacity + 1 AVFrame containers, so pushing,
   popping and releasing never allocates on the hot path. */
gsr_frame_queue *gsr_frame_queue_create(size_t capacity);
void gsr_frame_queue_destroy(gsr_frame_queue *queue);

/* Takes a reference on |frame| into a pool slot and never blocks. When the
   queue is full and |drop_oldest| is set the oldest entry is discarded (the
   encoder fills the resulting PTS gap with duplicates). Returns false when an
   entry was dropped or the queue is full/shut down. */
bool gsr_frame_queue_push(gsr_frame_queue *queue, AVFrame *frame, int64_t pts,
                          int64_t duplicates, bool force_iframe,
                          bool repeated_content, bool drop_oldest);

/* Pops one entry. |timeout_ms| <= 0 waits forever. Returns false on timeout or
   when the queue is shut down and empty. The caller owns out->frame until it
   calls gsr_frame_queue_release(). */
bool gsr_frame_queue_pop(gsr_frame_queue *queue, gsr_queued_frame *out, int timeout_ms);

/* Returns the popped frame to the queue's pool. Safe to call with a zeroed
   or NULL frame. */
void gsr_frame_queue_release(gsr_frame_queue *queue, gsr_queued_frame *item);

/* Stops accepting new frames and wakes all waiters. Queued frames are still
   returned by pop() so the encoder can drain them. */
void gsr_frame_queue_shutdown(gsr_frame_queue *queue);
bool gsr_frame_queue_is_shutdown(gsr_frame_queue *queue);

size_t gsr_frame_queue_depth(gsr_frame_queue *queue);
size_t gsr_frame_queue_capacity(gsr_frame_queue *queue);
uint64_t gsr_frame_queue_dropped(gsr_frame_queue *queue);

#endif /* GSR_FRAME_QUEUE_H */
