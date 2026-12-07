#include <mgl/graphics/image.h>
#include <mgl/system/fileutils.h>

#include <stdio.h>
#include <stdlib.h>
#include <assert.h>

#define STBI_NO_PSD
#define STBI_NO_TGA
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STB_IMAGE_IMPLEMENTATION
#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include "../external/stb_image.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace {
    mgl_image_format stbi_format_to_mgl_image_format(int stbi_format) {
        switch(stbi_format) {
            case STBI_grey:       return MGL_IMAGE_FORMAT_GRAY;
            case STBI_grey_alpha: return MGL_IMAGE_FORMAT_GRAY_ALPHA;
            case STBI_rgb:        return MGL_IMAGE_FORMAT_RGB;
            case STBI_rgb_alpha:  return MGL_IMAGE_FORMAT_RGBA;
        }
        assert(0);
        return MGL_IMAGE_FORMAT_RGBA;
    }

    size_t mgl_image_format_num_channels(mgl_image_format image_format) {
        switch(image_format) {
            case MGL_IMAGE_FORMAT_ALPHA:      return 1;
            case MGL_IMAGE_FORMAT_GRAY:       return 1;
            case MGL_IMAGE_FORMAT_GRAY_ALPHA: return 2;
            case MGL_IMAGE_FORMAT_RGB:        return 3;
            case MGL_IMAGE_FORMAT_RGBA:       return 4;
        }
        assert(0);
        return 4;
    }
}

extern "C" {

int mgl_image_load_from_file(mgl_image *self, const char *filepath) {
    self->data = NULL;
    self->width = 0;
    self->height = 0;
    self->format = MGL_IMAGE_FORMAT_RGBA;

    mgl_filedata filedata = {};
    if(mgl_load_file(filepath, &filedata, NULL) != 0)
        return -1;

    int format = 0;
    self->data = stbi_load_from_memory(filedata.data, (int)filedata.size, &self->width, &self->height, &format, 0);
    mgl_filedata_free(&filedata);
    if(!self->data) {
        fprintf(stderr, "mgl error: failed to load image %s, error: %s\n", filepath, stbi_failure_reason());
        mgl_image_unload(self);
        return -1;
    }
    self->format = stbi_format_to_mgl_image_format(format);

    return 0;
}

int mgl_image_load_from_memory(mgl_image *self, const unsigned char *data, size_t size) {
    self->data = NULL;
    self->width = 0;
    self->height = 0;
    self->format = MGL_IMAGE_FORMAT_RGBA;

    int format = 0;
    self->data = stbi_load_from_memory(data, (int)size, &self->width, &self->height, &format, 0);
    if(!self->data) {
        fprintf(stderr, "mgl error: failed to load image from memory, error: %s\n", stbi_failure_reason());
        mgl_image_unload(self);
        return -1;
    }
    self->format = stbi_format_to_mgl_image_format(format);

    return 0;
}

void mgl_image_unload(mgl_image *self) {
    if(self->data) {
        stbi_image_free(self->data);
        self->data = NULL;
    }
    self->width = 0;
    self->height = 0;
    self->format = MGL_IMAGE_FORMAT_RGBA;
}

size_t mgl_image_get_size(const mgl_image *self) {
    return (size_t)self->width * (size_t)self->height * mgl_image_format_num_channels(self->format);
}

int mgl_image_get_num_channels(const mgl_image *self) {
    return (int)mgl_image_format_num_channels(self->format);
}

}
