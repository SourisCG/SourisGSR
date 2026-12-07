#include "../../include/recorder/frame_queue.h"

#include <stdlib.h>
#include <string.h>

#include <libavutil/frame.h>

struct gsr_frame_queue {
    platform_mutex_t mutex;
    platform_condvar_t not_empty;

    gsr_queued_frame *items;
    size_t capacity;
    size_t head;
    size_t count;

    /* Pre-allocated AVFrame containers. Popped frames stay owned by the
       consumer but the container is returned through release(). */
    AVFrame **pool;
    size_t pool_size;
    size_t pool_free;

    bool shutdown;
    uint64_t dropped;
};

static bool pool_take_locked(gsr_frame_queue *queue, AVFrame **out_frame) {
    if (queue->pool_free == 0)
        return false;
    *out_frame = queue->pool[--queue->pool_free];
    return true;
}

static void pool_put_locked(gsr_frame_queue *queue, AVFrame *frame) {
    if (!frame)
        return;
    if (queue->pool_free < queue->pool_size)
        queue->pool[queue->pool_free++] = frame;
    else
        av_frame_free(&frame);
}

gsr_frame_queue *gsr_frame_queue_create(size_t capacity) {
    if (capacity == 0)
        capacity = 8;

    gsr_frame_queue *queue = (gsr_frame_queue*)calloc(1, sizeof(*queue));
    if (!queue)
        return NULL;

    queue->items = (gsr_queued_frame*)calloc(capacity, sizeof(gsr_queued_frame));
    queue->pool_size = capacity + 1;
    queue->pool = (AVFrame**)calloc(queue->pool_size, sizeof(AVFrame*));
    if (!queue->items || !queue->pool) {
        free(queue->items);
        free(queue->pool);
        free(queue);
        return NULL;
    }
    queue->capacity = capacity;

    for (size_t i = 0; i < queue->pool_size; ++i) {
        queue->pool[i] = av_frame_alloc();
        if (!queue->pool[i]) {
            for (size_t j = 0; j < i; ++j)
                av_frame_free(&queue->pool[j]);
            free(queue->items);
            free(queue->pool);
            free(queue);
            return NULL;
        }
        queue->pool_free = i + 1;
    }

    platform_mutex_init(&queue->mutex);
    platform_condvar_init(&queue->not_empty);
    return queue;
}

void gsr_frame_queue_destroy(gsr_frame_queue *queue) {
    if (!queue)
        return;

    platform_mutex_lock(&queue->mutex);
    queue->shutdown = true;
    for (size_t i = 0; i < queue->count; ++i) {
        const size_t index = (queue->head + i) % queue->capacity;
        if (queue->items[index].frame)
            av_frame_unref(queue->items[index].frame);
        memset(&queue->items[index], 0, sizeof(gsr_queued_frame));
    }
    queue->count = 0;
    platform_condvar_broadcast(&queue->not_empty);
    platform_mutex_unlock(&queue->mutex);

    /* Free the containers themselves once, including the ones that were in
       the free list. Consumers must have released their pops before destroy. */
    for (size_t i = 0; i < queue->pool_size; ++i)
        av_frame_free(&queue->pool[i]);

    platform_condvar_destroy(&queue->not_empty);
    platform_mutex_destroy(&queue->mutex);
    free(queue->items);
    free(queue->pool);
    free(queue);
}

bool gsr_frame_queue_push(gsr_frame_queue *queue, AVFrame *frame, int64_t pts,
                          int64_t duplicates, bool force_iframe,
                          bool repeated_content, bool drop_oldest) {
    if (!queue || !frame)
        return false;

    bool dropped = false;
    platform_mutex_lock(&queue->mutex);

    if (queue->shutdown) {
        platform_mutex_unlock(&queue->mutex);
        return false;
    }

    if (queue->count >= queue->capacity) {
        if (!drop_oldest) {
            platform_mutex_unlock(&queue->mutex);
            return false;
        }
        /* Discard the oldest entry and recycle its frame container. */
        gsr_queued_frame *oldest = &queue->items[queue->head];
        AVFrame *old_frame = oldest->frame;
        oldest->frame = NULL;
        queue->head = (queue->head + 1) % queue->capacity;
        --queue->count;
        ++queue->dropped;
        dropped = true;
        if (old_frame) {
            av_frame_unref(old_frame);
            pool_put_locked(queue, old_frame);
        }
    }

    AVFrame *slot = NULL;
    if (!pool_take_locked(queue, &slot)) {
        platform_mutex_unlock(&queue->mutex);
        return false;
    }

    av_frame_unref(slot);
    if (av_frame_ref(slot, frame) < 0) {
        pool_put_locked(queue, slot);
        platform_mutex_unlock(&queue->mutex);
        return false;
    }

    const size_t tail = (queue->head + queue->count) % queue->capacity;
    gsr_queued_frame *item = &queue->items[tail];
    item->frame = slot;
    item->pts = pts;
    item->duplicates = duplicates > 0 ? duplicates : 0;
    item->force_iframe = force_iframe;
    item->repeated_content = repeated_content;
    ++queue->count;

    platform_condvar_signal(&queue->not_empty);
    platform_mutex_unlock(&queue->mutex);
    return !dropped;
}

bool gsr_frame_queue_pop(gsr_frame_queue *queue, gsr_queued_frame *out, int timeout_ms) {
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
    memset(&queue->items[queue->head], 0, sizeof(gsr_queued_frame));
    queue->head = (queue->head + 1) % queue->capacity;
    --queue->count;
    platform_mutex_unlock(&queue->mutex);
    return true;
}

void gsr_frame_queue_release(gsr_frame_queue *queue, gsr_queued_frame *item) {
    if (!item)
        return;
    AVFrame *frame = item->frame;
    memset(item, 0, sizeof(*item));
    if (!frame)
        return;
    av_frame_unref(frame);
    if (!queue)
        return;
    platform_mutex_lock(&queue->mutex);
    pool_put_locked(queue, frame);
    platform_mutex_unlock(&queue->mutex);
}

void gsr_frame_queue_shutdown(gsr_frame_queue *queue) {
    if (!queue)
        return;
    platform_mutex_lock(&queue->mutex);
    queue->shutdown = true;
    platform_condvar_broadcast(&queue->not_empty);
    platform_mutex_unlock(&queue->mutex);
}

bool gsr_frame_queue_is_shutdown(gsr_frame_queue *queue) {
    if (!queue)
        return true;
    platform_mutex_lock(&queue->mutex);
    const bool shutdown = queue->shutdown;
    platform_mutex_unlock(&queue->mutex);
    return shutdown;
}

size_t gsr_frame_queue_depth(gsr_frame_queue *queue) {
    if (!queue)
        return 0;
    platform_mutex_lock(&queue->mutex);
    const size_t depth = queue->count;
    platform_mutex_unlock(&queue->mutex);
    return depth;
}

size_t gsr_frame_queue_capacity(gsr_frame_queue *queue) {
    return queue ? queue->capacity : 0;
}

uint64_t gsr_frame_queue_dropped(gsr_frame_queue *queue) {
    if (!queue)
        return 0;
    platform_mutex_lock(&queue->mutex);
    const uint64_t dropped = queue->dropped;
    platform_mutex_unlock(&queue->mutex);
    return dropped;
}
