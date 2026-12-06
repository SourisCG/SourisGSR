#ifndef GSR_EGL_CONTEXT_H
#define GSR_EGL_CONTEXT_H

#include "gpu_device.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>
#include <GL/glext.h>

#include <stdbool.h>

typedef struct {
    EGLDisplay display;
    EGLContext context;

    PFNEGLCREATEIMAGEKHRPROC eglCreateImageKHR;
    PFNEGLDESTROYIMAGEKHRPROC eglDestroyImageKHR;
    PFNEGLEXPORTDMABUFIMAGEQUERYMESAPROC eglExportDMABUFImageQueryMESA;
    PFNEGLEXPORTDMABUFIMAGEMESAPROC eglExportDMABUFImageMESA;
    void (*glEGLImageTargetTexture2DOES)(GLenum target, GLeglImageOES image);
} egl_context;

bool egl_context_init(egl_context *self, const gpu_device *gpu);
void egl_context_deinit(egl_context *self);

#endif
