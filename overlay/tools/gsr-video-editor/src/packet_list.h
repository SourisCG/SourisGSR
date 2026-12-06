#ifndef GSR_PACKET_LIST_H
#define GSR_PACKET_LIST_H

#include <libavcodec/packet.h>

#include <stdbool.h>

typedef struct {
    AVPacket **items;
    int count;
    int capacity;
} packet_list;

bool packet_list_push(packet_list *self, AVPacket *packet);
void packet_list_free(packet_list *self);

#endif
