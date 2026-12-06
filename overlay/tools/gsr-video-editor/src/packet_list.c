#include "packet_list.h"

#include <stdlib.h>

bool packet_list_push(packet_list *self, AVPacket *packet) {
    if (self->count == self->capacity) {
        const int capacity = self->capacity == 0 ? 32 : self->capacity * 2;
        AVPacket **items = realloc(self->items, (size_t)capacity * sizeof(AVPacket*));
        if (!items)
            return false;

        self->items = items;
        self->capacity = capacity;
    }

    AVPacket *item = av_packet_alloc();
    if (!item)
        return false;

    av_packet_move_ref(item, packet);
    self->items[self->count++] = item;
    return true;
}

void packet_list_free(packet_list *self) {
    for (int i = 0; i < self->count; ++i) {
        av_packet_free(&self->items[i]);
    }
    free(self->items);
    *self = (packet_list){0};
}
