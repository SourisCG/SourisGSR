#ifndef GSR_SHARED_TEXTURE_H
#define GSR_SHARED_TEXTURE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32

typedef struct egl_context egl_context;

/* Header at the start of the Win32 shared memory mapping used to hand video
   frames to the overlay. width * height * 4 RGBA bytes follow this struct. */
typedef struct {
    volatile uint32_t lock;
    uint32_t width;
    uint32_t height;
    volatile uint64_t frame_seq;
} SourisSharedVideoHeader;

typedef struct {
    void *mapping;
    unsigned char *base;
    size_t size;
    int width;
    int height;
    char name[256];
} shared_texture;

#else

#include "egl_context.h"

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

#endif

bool shared_texture_init(shared_texture *self, egl_context *egl, int width, int height);
void shared_texture_deinit(shared_texture *self);
bool shared_texture_has_size(const shared_texture *self, int width, int height);
void shared_texture_clear(shared_texture *self);

#endif
