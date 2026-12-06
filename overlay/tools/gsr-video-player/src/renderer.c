#include "renderer.h"
#include "video_shader.h"
#include "frame_layout.h"
#include "frame_color.h"

#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
#include <libavutil/hwcontext.h>

#include <va/va.h>
#include <va/va_drmcommon.h>
#include <drm_fourcc.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_DMA_OBJECTS  4
#define MAX_EGL_ATTRIBS  32

typedef struct {
    unsigned int ids[FRAME_LAYOUT_MAX_PLANES];
    frame_layout allocated;
    CUgraphicsResource cuda_resources[FRAME_LAYOUT_MAX_PLANES];
    int num_cuda_resources;
} plane_textures;

typedef struct {
    EGLImageKHR planes[FRAME_LAYOUT_MAX_PLANES];
    int dma_fds[MAX_DMA_OBJECTS];
    int num_dma_fds;
} vaapi_images;

struct renderer {
    egl_context *egl;
    void *va_display;
    cuda_loader *cuda;
    CUcontext cuda_ctx;

    video_shader shader;
    plane_textures textures;
    vaapi_images vaapi_images;

    AVFrame *frame;
    int video_width;
    int video_height;
    video_shader_params shader_params;
};

typedef struct {
    float kr, kb;
} luma_coefficients;

typedef struct {
    int internal_format;
    unsigned int format;
    unsigned int type;
} gl_texture_format;

static luma_coefficients colorspace_luma_coefficients(int colorspace) {
    switch (colorspace) {
    case AVCOL_SPC_SMPTE170M:
    case AVCOL_SPC_BT470BG:
        return (luma_coefficients){ .kr = 0.299f, .kb = 0.114f };
    case AVCOL_SPC_BT2020_NCL:
    case AVCOL_SPC_BT2020_CL:
        return (luma_coefficients){ .kr = 0.2627f, .kb = 0.0593f };
    default:
        return (luma_coefficients){ .kr = 0.2126f, .kb = 0.0722f };
    }
}

static void compute_yuv_to_rgb(int colorspace, int color_range, const frame_layout *layout,
                               float matrix_out[9], float offset_out[3]) {
    const luma_coefficients k = colorspace_luma_coefficients(colorspace);
    const float kg = 1.0f - k.kr - k.kb;
    const float cr_to_r = 2.0f * (1.0f - k.kr);
    const float cb_to_g = -2.0f * k.kb * (1.0f - k.kb) / kg;
    const float cr_to_g = -2.0f * k.kr * (1.0f - k.kr) / kg;
    const float cb_to_b = 2.0f * (1.0f - k.kb);

    const sample_format *samples = &layout->samples;
    const bool full_range = color_range == AVCOL_RANGE_JPEG;
    const float max_stored_value = (float)((1 << samples->storage_bits) - 1);
    const float normalized_to_code_value = max_stored_value / (float)(1 << samples->low_padding_bits);
    const float level_scale = (float)(1 << (samples->bit_depth - 8));
    const float max_code_value = (float)((1 << samples->bit_depth) - 1);

    const float luma_black = full_range ? 0.0f : 16.0f * level_scale;
    const float luma_range = full_range ? max_code_value : 219.0f * level_scale;
    const float chroma_center = 128.0f * level_scale;
    const float chroma_range = full_range ? max_code_value : 224.0f * level_scale;

    const float luma_scale = normalized_to_code_value / luma_range;
    const float chroma_scale = normalized_to_code_value / chroma_range;

    const component_order *order = &layout->order;
    offset_out[order->y] = luma_black / normalized_to_code_value;
    offset_out[order->cb] = chroma_center / normalized_to_code_value;
    offset_out[order->cr] = chroma_center / normalized_to_code_value;

    const float y_column[3]  = { luma_scale, luma_scale, luma_scale };
    const float cb_column[3] = { 0.0f, cb_to_g * chroma_scale, cb_to_b * chroma_scale };
    const float cr_column[3] = { cr_to_r * chroma_scale, cr_to_g * chroma_scale, 0.0f };

    memcpy(matrix_out + 3 * order->y, y_column, sizeof(y_column));
    memcpy(matrix_out + 3 * order->cb, cb_column, sizeof(cb_column));
    memcpy(matrix_out + 3 * order->cr, cr_column, sizeof(cr_column));
}

static int hw_frames_sw_format(const AVFrame *frame) {
    return frame->hw_frames_ctx ? ((const AVHWFramesContext*)frame->hw_frames_ctx->data)->sw_format : AV_PIX_FMT_NONE;
}

bool renderer_can_render_format(int format) {
    frame_layout layout;
    return format == AV_PIX_FMT_VAAPI || format == AV_PIX_FMT_CUDA || frame_layout_from_pixel_format(format, 0, 0, &layout);
}

static void create_textures(plane_textures *textures) {
    glGenTextures(FRAME_LAYOUT_MAX_PLANES, textures->ids);
    for (int i = 0; i < FRAME_LAYOUT_MAX_PLANES; i++) {
        glBindTexture(GL_TEXTURE_2D, textures->ids[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
}

renderer* renderer_create(egl_context *egl, void *va_display, cuda_loader *cuda, CUcontext cuda_ctx) {
    renderer *self = calloc(1, sizeof(*self));
    if (!self)
        return NULL;

    self->egl = egl;
    self->va_display = va_display;
    self->cuda = cuda;
    self->cuda_ctx = cuda_ctx;

    if (!video_shader_init(&self->shader)) {
        free(self);
        return NULL;
    }

    create_textures(&self->textures);
    return self;
}

static void release_frame(renderer *self) {
    vaapi_images *images = &self->vaapi_images;
    for (int i = 0; i < FRAME_LAYOUT_MAX_PLANES; i++) {
        if (images->planes[i])
            self->egl->eglDestroyImageKHR(self->egl->display, images->planes[i]);
        images->planes[i] = NULL;
    }

    for (int i = 0; i < images->num_dma_fds; i++)
        close(images->dma_fds[i]);
    images->num_dma_fds = 0;

    av_frame_free(&self->frame);
}

static bool check_cuda(renderer *self, CUresult result, const char *operation) {
    if (result == CUDA_SUCCESS)
        return true;
    const char *error = NULL;
    self->cuda->cuGetErrorString(result, &error);
    fprintf(stderr, "%s failed: %s\n", operation, error ? error : "?");
    return false;
}

static void unregister_cuda_textures(renderer *self) {
    plane_textures *textures = &self->textures;
    for (int i = 0; i < textures->num_cuda_resources; i++)
        self->cuda->cuGraphicsUnregisterResource(textures->cuda_resources[i]);
    textures->num_cuda_resources = 0;
}

void renderer_destroy(renderer *self) {
    if (!self)
        return;

    release_frame(self);
    if (self->cuda && self->textures.num_cuda_resources > 0
        && self->cuda->cuCtxPushCurrent(self->cuda_ctx) == CUDA_SUCCESS) {
        unregister_cuda_textures(self);
        CUcontext popped = NULL;
        self->cuda->cuCtxPopCurrent(&popped);
    }

    video_shader_deinit(&self->shader);
    glDeleteTextures(FRAME_LAYOUT_MAX_PLANES, self->textures.ids);
    free(self);
}

static void update_sample_region(renderer *self, const AVFrame *frame, int tex_width, int tex_height) {
    const int width = frame->width < tex_width ? frame->width : tex_width;
    const int height = frame->height < tex_height ? frame->height : tex_height;

    size_t crop_left = frame->crop_left;
    size_t crop_right = frame->crop_right;
    size_t crop_top = frame->crop_top;
    size_t crop_bottom = frame->crop_bottom;
    if (crop_left + crop_right > (size_t)width)
        crop_left = crop_right = 0;
    if (crop_top + crop_bottom > (size_t)height)
        crop_top = crop_bottom = 0;

    self->video_width = width - (int)(crop_left + crop_right);
    self->video_height = height - (int)(crop_top + crop_bottom);
    self->shader_params.sample_region = (texture_region){
        .left   = (float)crop_left / (float)tex_width,
        .top    = (float)crop_top / (float)tex_height,
        .right  = (float)(width - (int)crop_right) / (float)tex_width,
        .bottom = (float)(height - (int)crop_bottom) / (float)tex_height,
    };
}

static void update_color_conversion(renderer *self, const AVFrame *frame, const frame_layout *layout) {
    video_shader_params *params = &self->shader_params;
    params->hdr_to_sdr = frame_hdr_to_sdr(frame);
    compute_yuv_to_rgb(frame_colorspace(frame, params->hdr_to_sdr.transfer, layout->height), frame_color_range(frame),
                       layout, params->yuv_to_rgb, params->yuv_offset);
}

static void use_frame(renderer *self, AVFrame *frame, const frame_layout *layout) {
    update_sample_region(self, frame, layout->width, layout->height);
    update_color_conversion(self, frame, layout);
    self->shader_params.plane_layout = layout->planes;
    self->frame = av_frame_clone(frame);
}

static gl_texture_format get_gl_texture_format(const frame_plane *plane, const sample_format *samples) {
    const bool is_16bit = samples->storage_bits > 8;
    const unsigned int type = is_16bit ? GL_UNSIGNED_SHORT : GL_UNSIGNED_BYTE;
    if (plane->channels == 2)
        return (gl_texture_format){ .internal_format = is_16bit ? GL_RG16 : GL_RG8, .format = GL_RG, .type = type };
    return (gl_texture_format){ .internal_format = is_16bit ? GL_R16 : GL_R8, .format = GL_RED, .type = type };
}

static int bytes_per_sample(const sample_format *samples) {
    return samples->storage_bits > 8 ? 2 : 1;
}

static void allocate_textures(plane_textures *textures, const frame_layout *layout) {
    frame_plane planes[FRAME_LAYOUT_MAX_PLANES];
    const int num_planes = frame_layout_get_planes(layout, planes);
    for (int i = 0; i < num_planes; i++) {
        const gl_texture_format format = get_gl_texture_format(&planes[i], &layout->samples);
        glBindTexture(GL_TEXTURE_2D, textures->ids[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, format.internal_format, planes[i].width, planes[i].height, 0, format.format, format.type, NULL);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    textures->allocated = *layout;
}

static bool register_cuda_textures(renderer *self, int num_planes) {
    plane_textures *textures = &self->textures;
    for (int i = 0; i < num_planes; i++) {
        if (!check_cuda(self, self->cuda->cuGraphicsGLRegisterImage(&textures->cuda_resources[i], textures->ids[i], GL_TEXTURE_2D,
                                                                    CU_GRAPHICS_REGISTER_FLAGS_WRITE_DISCARD),
                        "cuGraphicsGLRegisterImage"))
            return false;
        textures->num_cuda_resources = i + 1;
    }
    return true;
}

static bool ensure_cuda_textures(renderer *self, const frame_layout *layout, int num_planes) {
    plane_textures *textures = &self->textures;
    if (frame_layouts_have_same_planes(&textures->allocated, layout) && textures->num_cuda_resources == num_planes)
        return true;

    unregister_cuda_textures(self);
    allocate_textures(textures, layout);
    return register_cuda_textures(self, num_planes);
}

static bool copy_cuda_plane(renderer *self, CUgraphicsResource resource, const uint8_t *src, int src_pitch,
                            size_t width_bytes, size_t height) {
    CUarray array = NULL;
    if (!check_cuda(self, self->cuda->cuGraphicsSubResourceGetMappedArray(&array, resource, 0, 0), "cuGraphicsSubResourceGetMappedArray"))
        return false;

    const CUDA_MEMCPY2D copy = {
        .srcMemoryType = CU_MEMORYTYPE_DEVICE,
        .srcDevice     = (CUdeviceptr)(uintptr_t)src,
        .srcPitch      = (size_t)src_pitch,
        .dstMemoryType = CU_MEMORYTYPE_ARRAY,
        .dstArray      = array,
        .WidthInBytes  = width_bytes,
        .Height        = height,
    };
    return check_cuda(self, self->cuda->cuMemcpy2D(&copy), "cuMemcpy2D");
}

static bool copy_frame_to_cuda_textures(renderer *self, const AVFrame *frame, const frame_layout *layout) {
    frame_plane planes[FRAME_LAYOUT_MAX_PLANES];
    const int num_planes = frame_layout_get_planes(layout, planes);
    CUgraphicsResource *resources = self->textures.cuda_resources;
    if (!check_cuda(self, self->cuda->cuGraphicsMapResources(num_planes, resources, 0), "cuGraphicsMapResources"))
        return false;

    bool copied = true;
    for (int i = 0; i < num_planes && copied; i++) {
        const size_t width_bytes = (size_t)planes[i].width * planes[i].channels * bytes_per_sample(&layout->samples);
        copied = copy_cuda_plane(self, resources[i], frame->data[i], frame->linesize[i], width_bytes, (size_t)planes[i].height);
    }

    self->cuda->cuGraphicsUnmapResources(num_planes, resources, 0);
    return copied;
}

static bool set_frame_cuda(renderer *self, AVFrame *frame) {
    if (!self->cuda || !self->cuda_ctx) {
        fprintf(stderr, "renderer: CUDA frame but renderer has no CUDA context\n");
        return false;
    }

    frame_layout layout;
    if (!frame_layout_from_pixel_format(hw_frames_sw_format(frame), frame->width, frame->height, &layout)) {
        fprintf(stderr, "renderer: unsupported CUDA frame format %d\n", hw_frames_sw_format(frame));
        return false;
    }

    frame_plane planes[FRAME_LAYOUT_MAX_PLANES];
    const int num_planes = frame_layout_get_planes(&layout, planes);
    if (!check_cuda(self, self->cuda->cuCtxPushCurrent(self->cuda_ctx), "cuCtxPushCurrent"))
        return false;

    const bool uploaded = ensure_cuda_textures(self, &layout, num_planes) && copy_frame_to_cuda_textures(self, frame, &layout);

    CUcontext popped = NULL;
    self->cuda->cuCtxPopCurrent(&popped);
    if (!uploaded)
        return false;

    release_frame(self);
    use_frame(self, frame, &layout);
    return true;
}

static void upload_plane(unsigned int texture, const frame_plane *plane, const gl_texture_format *format, int row_length, const void *data) {
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, row_length);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, plane->width, plane->height, format->format, format->type, data);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
}

static void upload_planes(const plane_textures *textures, const frame_layout *layout, const AVFrame *frame) {
    frame_plane planes[FRAME_LAYOUT_MAX_PLANES];
    const int num_planes = frame_layout_get_planes(layout, planes);
    for (int i = 0; i < num_planes; i++) {
        const gl_texture_format format = get_gl_texture_format(&planes[i], &layout->samples);
        const int bytes_per_pixel = planes[i].channels * bytes_per_sample(&layout->samples);
        upload_plane(textures->ids[i], &planes[i], &format, frame->linesize[i] / bytes_per_pixel, frame->data[i]);
    }
}

static bool set_frame_software(renderer *self, AVFrame *frame) {
    frame_layout layout;
    if (!frame_layout_from_pixel_format(frame->format, frame->width, frame->height, &layout)) {
        fprintf(stderr, "renderer: unsupported frame format %d\n", frame->format);
        return false;
    }

    if (!frame_layouts_have_same_planes(&self->textures.allocated, &layout))
        allocate_textures(&self->textures, &layout);
    upload_planes(&self->textures, &layout, frame);

    release_frame(self);
    use_frame(self, frame, &layout);
    return true;
}

static EGLImageKHR import_dma_buf_layer(renderer *self, const VADRMPRIMESurfaceDescriptor *desc, int layer,
                                        const frame_plane *plane, uint32_t drm_format) {
    const uint32_t object = desc->layers[layer].object_index[0];
    const uint64_t modifier = desc->objects[object].drm_format_modifier;

    EGLint attribs[MAX_EGL_ATTRIBS];
    int n = 0;
    attribs[n++] = EGL_WIDTH;                     attribs[n++] = plane->width;
    attribs[n++] = EGL_HEIGHT;                    attribs[n++] = plane->height;
    attribs[n++] = EGL_LINUX_DRM_FOURCC_EXT;      attribs[n++] = (EGLint)drm_format;
    attribs[n++] = EGL_DMA_BUF_PLANE0_FD_EXT;     attribs[n++] = desc->objects[object].fd;
    attribs[n++] = EGL_DMA_BUF_PLANE0_OFFSET_EXT; attribs[n++] = (EGLint)desc->layers[layer].offset[0];
    attribs[n++] = EGL_DMA_BUF_PLANE0_PITCH_EXT;  attribs[n++] = (EGLint)desc->layers[layer].pitch[0];
    if (modifier != DRM_FORMAT_MOD_INVALID) {
        attribs[n++] = EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT; attribs[n++] = (EGLint)(modifier & 0xffffffffu);
        attribs[n++] = EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT; attribs[n++] = (EGLint)(modifier >> 32);
    }
    attribs[n++] = EGL_NONE;

    EGLImageKHR image = self->egl->eglCreateImageKHR(self->egl->display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, attribs);
    if (!image)
        fprintf(stderr, "eglCreateImageKHR(layer %d) failed (modifier=0x%llx)\n", layer, (unsigned long long)modifier);
    return image;
}

static void bind_image_to_texture(renderer *self, unsigned int texture, EGLImageKHR image) {
    glBindTexture(GL_TEXTURE_2D, texture);
    self->egl->glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, image);
    glBindTexture(GL_TEXTURE_2D, 0);
}

static bool is_cr_first_drm_format(uint32_t drm_format) {
    return drm_format == DRM_FORMAT_RG88 || drm_format == DRM_FORMAT_RG1616;
}

static bool is_cr_first_va_fourcc(uint32_t fourcc) {
    return fourcc == VA_FOURCC_YV12 || fourcc == VA_FOURCC_YV16;
}

static void swap_chroma_order(frame_layout *layout) {
    layout->order = (component_order){ .y = layout->order.y, .cb = layout->order.cr, .cr = layout->order.cb };
}

static bool get_vaapi_frame_layout(const AVFrame *frame, const VADRMPRIMESurfaceDescriptor *desc, frame_layout *layout,
                                   uint32_t import_drm_formats[FRAME_LAYOUT_MAX_PLANES]) {
    const int width = (int)desc->width;
    const int height = (int)desc->height;
    if (desc->num_layers == 1)
        return frame_layout_from_packed_drm_format(desc->layers[0].drm_format, width, height, layout, &import_drm_formats[0]);

    frame_plane planes[FRAME_LAYOUT_MAX_PLANES];
    if (!frame_layout_from_pixel_format(hw_frames_sw_format(frame), width, height, layout)
        || frame_layout_get_planes(layout, planes) != (int)desc->num_layers)
        return false;

    for (uint32_t i = 0; i < desc->num_layers; i++)
        import_drm_formats[i] = desc->layers[i].drm_format;

    const bool cr_first = layout->planes == PLANE_LAYOUT_SEMI_PLANAR ? is_cr_first_drm_format(desc->layers[1].drm_format) : is_cr_first_va_fourcc(desc->fourcc);
    if (cr_first)
        swap_chroma_order(layout);
    return true;
}

static bool set_frame_vaapi(renderer *self, AVFrame *frame) {
    const VASurfaceID surface = (VASurfaceID)(uintptr_t)frame->data[3];
    if (surface == VA_INVALID_ID)
        return false;

    vaSyncSurface(self->va_display, surface);

    VADRMPRIMESurfaceDescriptor desc = {0};
    const VAStatus status = vaExportSurfaceHandle(self->va_display, surface, VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2,
                                                  VA_EXPORT_SURFACE_READ_ONLY | VA_EXPORT_SURFACE_SEPARATE_LAYERS, &desc);
    if (status != VA_STATUS_SUCCESS) {
        fprintf(stderr, "vaExportSurfaceHandle failed: %d\n", status);
        return false;
    }

    if (desc.num_objects < 1 || desc.num_objects > MAX_DMA_OBJECTS) {
        fprintf(stderr, "renderer: unexpected VAAPI surface layout (objects=%u)\n", desc.num_objects);
        for (uint32_t i = 0; i < desc.num_objects; i++)
            close(desc.objects[i].fd);
        return false;
    }

    release_frame(self);
    vaapi_images *images = &self->vaapi_images;
    images->num_dma_fds = (int)desc.num_objects;
    for (uint32_t i = 0; i < desc.num_objects; i++)
        images->dma_fds[i] = desc.objects[i].fd;

    frame_layout layout;
    uint32_t import_drm_formats[FRAME_LAYOUT_MAX_PLANES];
    if (!get_vaapi_frame_layout(frame, &desc, &layout, import_drm_formats)) {
        fprintf(stderr, "renderer: unsupported VAAPI surface layout (layers=%u, first layer format=0x%x)\n",
                desc.num_layers, desc.layers[0].drm_format);
        return false;
    }

    frame_plane planes[FRAME_LAYOUT_MAX_PLANES];
    const int num_planes = frame_layout_get_planes(&layout, planes);
    for (int i = 0; i < num_planes; i++) {
        images->planes[i] = import_dma_buf_layer(self, &desc, i, &planes[i], import_drm_formats[i]);
        if (!images->planes[i])
            return false;
        bind_image_to_texture(self, self->textures.ids[i], images->planes[i]);
    }
    self->textures.allocated = (frame_layout){0};

    use_frame(self, frame, &layout);
    return true;
}

bool renderer_set_frame(renderer *self, AVFrame *frame) {
    switch (frame->format) {
    case AV_PIX_FMT_VAAPI:
        return set_frame_vaapi(self, frame);
    case AV_PIX_FMT_CUDA:
        return set_frame_cuda(self, frame);
    default:
        return set_frame_software(self, frame);
    }
}

void renderer_draw(renderer *self, const render_target *target) {
    if (!self->frame || self->video_width <= 0 || self->video_height <= 0)
        return;

    glBindFramebuffer(GL_FRAMEBUFFER, target->framebuffer);
    glViewport(0, 0, target->width, target->height);
    video_shader_draw(&self->shader, &self->shader_params, self->textures.ids);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glFlush();
}
