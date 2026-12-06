#ifndef GSR_RENDERER_H
#define GSR_RENDERER_H

#include "cuda_loader.h"
#include "egl_context.h"

#include <stdbool.h>

typedef struct AVFrame AVFrame;
typedef struct renderer renderer;

typedef struct {
    unsigned int framebuffer;
    int width;
    int height;
} render_target;

renderer* renderer_create(egl_context *egl, void *va_display, cuda_loader *cuda, CUcontext cuda_ctx);
void renderer_destroy(renderer *self);

bool renderer_can_render_format(int format);
bool renderer_set_frame(renderer *self, AVFrame *frame);
void renderer_draw(renderer *self, const render_target *target);

#endif
