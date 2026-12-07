/* SourisGSR — bounded packet queue that moves muxer/disk writes off the
   capture thread.
   Copyright (C) 2026 SourisGSR Contributors
   License: GPL-3.0-only */

#ifndef GSR_PACKET_QUEUE_H
#define GSR_PACKET_QUEUE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../platform/platform.h"

typedef struct AVCodecContext AVCodecContext;
typedef struct AVPacket AVPacket;

typedef struct {
    AVPacket *packet;            /* owned by the queue / consumer */
    AVCodecContext *codec_context;
    int stream_index;
    /* Raw (pre-normalization) timestamps, used to pick the first keyframe. */
    int64_t raw_pts;
    int64_t raw_dts;
    /* Timestamps relative to the recording's first packet, used by the replay
       buffer on the capture thread. */
    int64_t normalized_pts;
    int64_t normalized_dts;
    /* Timestamp passed to avcodec_receive_packet; used for audio packets that
       do not carry their own pts. */
    int64_t fallback_pts;
} gsr_queued_packet;

typedef struct gsr_packet_queue gsr_packet_queue;

gsr_packet_queue *gsr_packet_queue_create(size_t max_packets, size_t max_bytes);
void gsr_packet_queue_destroy(gsr_packet_queue *queue);

/* Clones |packet| into the queue. Waits up to |timeout_ms| for room (<= 0
   waits forever). If the queue is still full the oldest queued packet is
   dropped, so capture never blocks on a slow disk. Returns false when a
   packet had to be dropped. */
bool gsr_packet_queue_push(gsr_packet_queue *queue, AVPacket *packet,
                           AVCodecContext *codec_context, int stream_index,
                           int64_t raw_pts, int64_t raw_dts,
                           int64_t normalized_pts, int64_t normalized_dts,
                           int64_t fallback_pts,
                           int timeout_ms);

/* Pops one packet. |timeout_ms| <= 0 waits forever. Returns false on timeout
   or when the queue is shut down and empty. The caller owns out->packet. */
bool gsr_packet_queue_pop(gsr_packet_queue *queue, gsr_queued_packet *out, int timeout_ms);

/* Stops accepting new packets and wakes all waiters. Queued packets are still
   returned by pop() so the writer can drain. */
void gsr_packet_queue_shutdown(gsr_packet_queue *queue);
bool gsr_packet_queue_is_shutdown(gsr_packet_queue *queue);

/* Blocks until the queue is empty (used before writing a trailer / closing a
   file). Returns false on timeout. */
bool gsr_packet_queue_flush(gsr_packet_queue *queue, int timeout_ms);

size_t gsr_packet_queue_depth(gsr_packet_queue *queue);
size_t gsr_packet_queue_bytes(gsr_packet_queue *queue);
uint64_t gsr_packet_queue_dropped(gsr_packet_queue *queue);

#endif /* GSR_PACKET_QUEUE_H */
