#include "egl_context.h"

#include <stdio.h>
#include <string.h>

#define MAX_EGL_DEVICES 32

static bool device_node_matches(PFNEGLQUERYDEVICESTRINGEXTPROC query_device_string, EGLDeviceEXT device,
                                EGLint node_name, const char *node_path) {
    if (!node_path[0])
        return false;
    const char *device_node_path = query_device_string(device, node_name);
    return device_node_path && strcmp(device_node_path, node_path) == 0;
}

static EGLDeviceEXT find_egl_device(const gpu_device *gpu) {
    PFNEGLQUERYDEVICESEXTPROC query_devices = (PFNEGLQUERYDEVICESEXTPROC)eglGetProcAddress("eglQueryDevicesEXT");
    PFNEGLQUERYDEVICESTRINGEXTPROC query_device_string = (PFNEGLQUERYDEVICESTRINGEXTPROC)eglGetProcAddress("eglQueryDeviceStringEXT");
    if (!query_devices || !query_device_string) {
        fprintf(stderr, "EGL device enumeration is not supported\n");
        return EGL_NO_DEVICE_EXT;
    }

    EGLDeviceEXT devices[MAX_EGL_DEVICES];
    EGLint num_devices = 0;
    if (!query_devices(MAX_EGL_DEVICES, devices, &num_devices))
        return EGL_NO_DEVICE_EXT;

    for (EGLint i = 0; i < num_devices; i++) {
        if (device_node_matches(query_device_string, devices[i], EGL_DRM_RENDER_NODE_FILE_EXT, gpu->render_node_path)
            || device_node_matches(query_device_string, devices[i], EGL_DRM_DEVICE_FILE_EXT, gpu->primary_node_path))
            return devices[i];
    }

    fprintf(stderr, "no EGL device found for %s\n", gpu->render_node_path);
    return EGL_NO_DEVICE_EXT;
}

static bool has_extension(EGLDisplay display, const char *extension) {
    const char *extensions = eglQueryString(display, EGL_EXTENSIONS);
    if (!extensions)
        return false;

    const size_t length = strlen(extension);
    for (const char *match = strstr(extensions, extension); match; match = strstr(match + length, extension)) {
        const bool starts_at_word = match == extensions || match[-1] == ' ';
        const bool ends_at_word = match[length] == ' ' || match[length] == '\0';
        if (starts_at_word && ends_at_word)
            return true;
    }
    return false;
}

static bool choose_config(EGLDisplay display, EGLConfig *config) {
    if (has_extension(display, "EGL_KHR_no_config_context")) {
        *config = EGL_NO_CONFIG_KHR;
        return true;
    }

    const EGLint attribs[] = {
        EGL_SURFACE_TYPE,    EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
        EGL_NONE,
    };
    EGLint num_configs = 0;
    return eglChooseConfig(display, attribs, config, 1, &num_configs) && num_configs > 0;
}

static bool load_extension_functions(egl_context *self) {
    self->eglCreateImageKHR = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
    self->eglDestroyImageKHR = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
    self->eglExportDMABUFImageQueryMESA = (PFNEGLEXPORTDMABUFIMAGEQUERYMESAPROC)eglGetProcAddress("eglExportDMABUFImageQueryMESA");
    self->eglExportDMABUFImageMESA = (PFNEGLEXPORTDMABUFIMAGEMESAPROC)eglGetProcAddress("eglExportDMABUFImageMESA");
    self->glEGLImageTargetTexture2DOES =(void (*)(GLenum, GLeglImageOES))eglGetProcAddress("glEGLImageTargetTexture2DOES");

    return self->eglCreateImageKHR && self->eglDestroyImageKHR && self->eglExportDMABUFImageQueryMESA
        && self->eglExportDMABUFImageMESA && self->glEGLImageTargetTexture2DOES;
}

bool egl_context_init(egl_context *self, const gpu_device *gpu) {
    memset(self, 0, sizeof(*self));
    self->display = EGL_NO_DISPLAY;
    self->context = EGL_NO_CONTEXT;

    const EGLDeviceEXT device = find_egl_device(gpu);
    if (device == EGL_NO_DEVICE_EXT)
        return false;

    self->display = eglGetPlatformDisplay(EGL_PLATFORM_DEVICE_EXT, device, NULL);
    if (self->display == EGL_NO_DISPLAY || !eglInitialize(self->display, NULL, NULL)) {
        fprintf(stderr, "failed to initialize EGL display\n");
        self->display = EGL_NO_DISPLAY;
        return false;
    }

    EGLConfig config;
    if (!eglBindAPI(EGL_OPENGL_API) || !choose_config(self->display, &config)) {
        fprintf(stderr, "failed to find an EGL config for OpenGL\n");
        egl_context_deinit(self);
        return false;
    }

    self->context = eglCreateContext(self->display, config, EGL_NO_CONTEXT, NULL);
    if (self->context == EGL_NO_CONTEXT || !eglMakeCurrent(self->display, EGL_NO_SURFACE, EGL_NO_SURFACE, self->context)) {
        fprintf(stderr, "failed to create EGL context\n");
        egl_context_deinit(self);
        return false;
    }

    if (!load_extension_functions(self)) {
        fprintf(stderr, "required EGL extension functions are not available\n");
        egl_context_deinit(self);
        return false;
    }
    return true;
}

void egl_context_deinit(egl_context *self) {
    if (self->display == EGL_NO_DISPLAY)
        return;

    eglMakeCurrent(self->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (self->context != EGL_NO_CONTEXT)
        eglDestroyContext(self->display, self->context);
    eglTerminate(self->display);
    self->context = EGL_NO_CONTEXT;
    self->display = EGL_NO_DISPLAY;
}
