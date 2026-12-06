#include "shared_texture.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void create_texture(shared_texture *self) {
    glGenTextures(1, &self->texture);
    glBindTexture(GL_TEXTURE_2D, self->texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, self->width, self->height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glBindTexture(GL_TEXTURE_2D, 0);
}

static bool create_framebuffer(shared_texture *self) {
    glGenFramebuffers(1, &self->framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, self->framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, self->texture, 0);
    const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return complete;
}

static bool export_dmabuf(shared_texture *self, egl_context *egl) {
    EGLImageKHR image = egl->eglCreateImageKHR(egl->display, egl->context, EGL_GL_TEXTURE_2D_KHR,
                                               (EGLClientBuffer)(uintptr_t)self->texture, NULL);
    if (!image) {
        fprintf(stderr, "eglCreateImageKHR failed for the output texture\n");
        return false;
    }

    int fourcc = 0;
    int num_planes = 0;
    EGLuint64KHR modifier = 0;
    EGLint stride = 0;
    EGLint offset = 0;
    const bool queried = egl->eglExportDMABUFImageQueryMESA(egl->display, image, &fourcc, &num_planes, &modifier);
    const bool exported = queried && num_planes == 1
        && egl->eglExportDMABUFImageMESA(egl->display, image, &self->dmabuf.fd, &stride, &offset);
    egl->eglDestroyImageKHR(egl->display, image);

    if (!exported) {
        fprintf(stderr, "failed to export the output texture as a dmabuf (planes: %d)\n", num_planes);
        return false;
    }

    self->dmabuf.fourcc = (uint32_t)fourcc;
    self->dmabuf.stride = stride;
    self->dmabuf.offset = offset;
    self->dmabuf.modifier = modifier;
    return true;
}

bool shared_texture_init(shared_texture *self, egl_context *egl, int width, int height) {
    memset(self, 0, sizeof(*self));
    self->width = width;
    self->height = height;
    self->dmabuf.fd = -1;

    create_texture(self);
    if (!create_framebuffer(self)) {
        fprintf(stderr, "the output framebuffer is incomplete\n");
        shared_texture_deinit(self);
        return false;
    }

    if (!export_dmabuf(self, egl)) {
        shared_texture_deinit(self);
        return false;
    }
    return true;
}

void shared_texture_deinit(shared_texture *self) {
    if (!self->texture)
        return;

    if (self->dmabuf.fd >= 0)
        close(self->dmabuf.fd);
    if (self->framebuffer)
        glDeleteFramebuffers(1, &self->framebuffer);
    glDeleteTextures(1, &self->texture);
    memset(self, 0, sizeof(*self));
}

bool shared_texture_has_size(const shared_texture *self, int width, int height) {
    return self->texture && self->width == width && self->height == height;
}

void shared_texture_clear(shared_texture *self) {
    glBindFramebuffer(GL_FRAMEBUFFER, self->framebuffer);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glFlush();
}
