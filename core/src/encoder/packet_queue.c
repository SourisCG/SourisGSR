#include "../../include/encoder/packet_queue.h"

#include <stdlib.h>
#include <string.h>
#include <libavcodec/packet.h>

struct gsr_packet_queue {
    platform_mutex_t mutex;
    platform_condvar_t not_empty;
    platform_condvar_t not_full;

    gsr_queued_packet *items;
    size_t capacity;
    size_t head;
    size_t count;
    size_t bytes;
    size_t max_bytes;
    bool shutdown;
    uint64_t dropped;
};

gsr_packet_queue *gsr_packet_queue_create(size_t max_packets, size_t max_bytes) {
    if (max_packets == 0)
        max_packets = 256;
    gsr_packet_queue *queue = (gsr_packet_queue*)calloc(1, sizeof(*queue));
    if (!queue)
        return NULL;

    queue->items = (gsr_queued_packet*)calloc(max_packets, sizeof(gsr_queued_packet));
    if (!queue->items) {
        free(queue);
        return NULL;
    }
    queue->capacity = max_packets;
    queue->max_bytes = max_bytes;

    platform_mutex_init(&queue->mutex);
    platform_condvar_init(&queue->not_empty);
    platform_condvar_init(&queue->not_full);
    return queue;
}

static void clear_packet(gsr_queued_packet *item) {
    if (item->packet)
        av_packet_free(&item->packet);
    memset(item, 0, sizeof(*item));
}

void gsr_packet_queue_destroy(gsr_packet_queue *queue) {
    if (!queue)
        return;

    platform_mutex_lock(&queue->mutex);
    queue->shutdown = true;
    for (size_t i = 0; i < queue->count; ++i) {
        size_t index = (queue->head + i) % queue->capacity;
        clear_packet(&queue->items[index]);
    }
    queue->count = 0;
    queue->bytes = 0;
    platform_condvar_broadcast(&queue->not_empty);
    platform_condvar_broadcast(&queue->not_full);
    platform_mutex_unlock(&queue->mutex);

    platform_condvar_destroy(&queue->not_empty);
    platform_condvar_destroy(&queue->not_full);
    platform_mutex_destroy(&queue->mutex);
    free(queue->items);
    free(queue);
}

static bool has_room(const gsr_packet_queue *queue, size_t packet_bytes) {
    if (queue->count >= queue->capacity)
        return false;
    if (queue->max_bytes > 0 && queue->bytes + packet_bytes > queue->max_bytes)
        return false;
    return true;
}

bool gsr_packet_queue_push(gsr_packet_queue *queue, AVPacket *packet,
                           AVCodecContext *codec_context, int stream_index,
                           int64_t raw_pts, int64_t raw_dts,
                           int64_t normalized_pts, int64_t normalized_dts,
                           int64_t fallback_pts,
                           int timeout_ms) {
    if (!queue || !packet)
        return false;

    AVPacket *clone = av_packet_clone(packet);
    if (!clone)
        return false;
    const size_t packet_bytes = (size_t)(clone->size > 0 ? clone->size : 0);

    bool dropped = false;
    platform_mutex_lock(&queue->mutex);
    if (!has_room(queue, packet_bytes)) {
        /* Give the writer a short chance to make progress before sacrificing
           the oldest packet. Capture must never wait for disk I/O. */
        if (timeout_ms != 0 && !queue->shutdown) {
            platform_condvar_wait(&queue->not_full, &queue->mutex, timeout_ms < 0 ? 20 : timeout_ms);
        }
    }

    if (!has_room(queue, packet_bytes) && queue->count > 0) {
        gsr_queued_packet *oldest = &queue->items[queue->head];
        queue->bytes -= (size_t)(oldest->packet && oldest->packet->size > 0 ? oldest->packet->size : 0);
        clear_packet(oldest);
        queue->head = (queue->head + 1) % queue->capacity;
        --queue->count;
        ++queue->dropped;
        dropped = true;
    }

    if (queue->shutdown || !has_room(queue, packet_bytes)) {
        platform_mutex_unlock(&queue->mutex);
        av_packet_free(&clone);
        return false;
    }

    size_t tail = (queue->head + queue->count) % queue->capacity;
    gsr_queued_packet *item = &queue->items[tail];
    item->packet = clone;
    item->codec_context = codec_context;
    item->stream_index = stream_index;
    item->raw_pts = raw_pts;
    item->raw_dts = raw_dts;
    item->normalized_pts = normalized_pts;
    item->normalized_dts = normalized_dts;
    item->fallback_pts = fallback_pts;
    ++queue->count;
    queue->bytes += packet_bytes;
    platform_condvar_signal(&queue->not_empty);
    platform_mutex_unlock(&queue->mutex);
    return !dropped;
}

bool gsr_packet_queue_pop(gsr_packet_queue *queue, gsr_queued_packet *out, int timeout_ms) {
    if (!queue || !out)
        return false;
    memset(out, 0, sizeof(*out));

    platform_mutex_lock(&queue->mutex);
    while (queue->count == 0 && !queue->shutdown) {
        if (!platform_condvar_wait(&queue->not_empty, &queue->mutex, timeout_ms))
            break;
    }
    if (queue->count == 0) {
        platform_mutex_unlock(&queue->mutex);
        return false;
    }

    *out = queue->items[queue->head];
    memset(&queue->items[queue->head], 0, sizeof(gsr_queued_packet));
    queue->head = (queue->head + 1) % queue->capacity;
    --queue->count;
    if (out->packet && out->packet->size > 0)
        queue->bytes -= (size_t)out->packet->size;
    platform_condvar_signal(&queue->not_full);
    platform_mutex_unlock(&queue->mutex);
    return true;
}

void gsr_packet_queue_shutdown(gsr_packet_queue *queue) {
    if (!queue)
        return;
    platform_mutex_lock(&queue->mutex);
    queue->shutdown = true;
    platform_condvar_broadcast(&queue->not_empty);
    platform_condvar_broadcast(&queue->not_full);
    platform_mutex_unlock(&queue->mutex);
}

bool gsr_packet_queue_is_shutdown(gsr_packet_queue *queue) {
    if (!queue)
        return true;
    platform_mutex_lock(&queue->mutex);
    const bool shutdown = queue->shutdown;
    platform_mutex_unlock(&queue->mutex);
    return shutdown;
}

bool gsr_packet_queue_flush(gsr_packet_queue *queue, int timeout_ms) {
    if (!queue)
        return false;
    platform_mutex_lock(&queue->mutex);
    while (queue->count > 0) {
        if (!platform_condvar_wait(&queue->not_full, &queue->mutex, timeout_ms)) {
            platform_mutex_unlock(&queue->mutex);
            return false;
        }
    }
    platform_mutex_unlock(&queue->mutex);
    return true;
}

size_t gsr_packet_queue_depth(gsr_packet_queue *queue) {
    if (!queue)
        return 0;
    platform_mutex_lock(&queue->mutex);
    const size_t depth = queue->count;
    platform_mutex_unlock(&queue->mutex);
    return depth;
}

size_t gsr_packet_queue_bytes(gsr_packet_queue *queue) {
    if (!queue)
        return 0;
    platform_mutex_lock(&queue->mutex);
    const size_t bytes = queue->bytes;
    platform_mutex_unlock(&queue->mutex);
    return bytes;
}

uint64_t gsr_packet_queue_dropped(gsr_packet_queue *queue) {
    if (!queue)
        return 0;
    platform_mutex_lock(&queue->mutex);
    const uint64_t dropped = queue->dropped;
    platform_mutex_unlock(&queue->mutex);
    return dropped;
}
