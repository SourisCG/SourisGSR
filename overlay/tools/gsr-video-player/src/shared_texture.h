#ifndef GSR_SHARED_TEXTURE_H
#define GSR_SHARED_TEXTURE_H

#include "egl_context.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int fd;
    uint32_t fourcc;
    int32_t stride;
    int32_t offset;
    uint64_t modifier;
} dmabuf_plane;

typedef struct {
    unsigned int texture;
    unsigned int framebuffer;
    int width;
    int height;
    dmabuf_plane dmabuf;
} shared_texture;

bool shared_texture_init(shared_texture *self, egl_context *egl, int width, int height);
void shared_texture_deinit(shared_texture *self);
bool shared_texture_has_size(const shared_texture *self, int width, int height);
void shared_texture_clear(shared_texture *self);

#endif
