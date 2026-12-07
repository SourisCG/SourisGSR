#include <mgl/mgl.h>
#include <mgl/graphics/texture.h>
#include <mgl/graphics/image.h>
#include <mgl/graphics/rectangle.h>
#include <mgl/graphics/sprite.h>
#include <mgl/graphics/shader.h>
#include <mgl/graphics/vertex.h>
#include <mgl/graphics/vertex_buffer.h>
#include <mgl/system/fileutils.h>

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdint.h>

namespace {

unsigned int white_texture = 0;
const mgl_texture *current_texture = nullptr;

void ensure_white_texture() {
    if(white_texture)
        return;
    mgl_context *context = mgl_get_context();
    if(!context->gl.glGenTextures)
        return;

    const unsigned char pixel[4] = {255, 255, 255, 255};
    context->gl.glGenTextures(1, &white_texture);
    if(!white_texture)
        return;

    context->gl.glBindTexture(GL_TEXTURE_2D, white_texture);
    context->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    context->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    context->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    context->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    context->gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
}

int texture_format_to_opengl_format(mgl_texture_format format) {
    switch(format) {
        case MGL_TEXTURE_FORMAT_ALPHA:      return GL_ALPHA8;
        case MGL_TEXTURE_FORMAT_GRAY:       return GL_LUMINANCE8;
        case MGL_TEXTURE_FORMAT_GRAY_ALPHA: return GL_LUMINANCE8_ALPHA8;
        case MGL_TEXTURE_FORMAT_RGB:        return GL_RGB8;
        case MGL_TEXTURE_FORMAT_RGBA:       return GL_RGBA8;
    }
    return 0;
}

int texture_format_to_compressed_opengl_format(mgl_texture_format format) {
    switch(format) {
        case MGL_TEXTURE_FORMAT_ALPHA:      return GL_ALPHA8;
        case MGL_TEXTURE_FORMAT_GRAY:       return GL_LUMINANCE8;
        case MGL_TEXTURE_FORMAT_GRAY_ALPHA: return GL_LUMINANCE8_ALPHA8;
        case MGL_TEXTURE_FORMAT_RGB:        return GL_COMPRESSED_RGB_S3TC_DXT1_EXT;
        case MGL_TEXTURE_FORMAT_RGBA:       return GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
    }
    return 0;
}

int texture_format_to_source_opengl_format(mgl_texture_format format) {
    switch(format) {
        case MGL_TEXTURE_FORMAT_ALPHA:      return GL_ALPHA;
        case MGL_TEXTURE_FORMAT_GRAY:       return GL_LUMINANCE;
        case MGL_TEXTURE_FORMAT_GRAY_ALPHA: return GL_LUMINANCE_ALPHA;
        case MGL_TEXTURE_FORMAT_RGB:        return GL_RGB;
        case MGL_TEXTURE_FORMAT_RGBA:       return GL_RGBA;
    }
    return 0;
}

mgl_texture_format image_format_to_texture_format(mgl_image_format image_format) {
    switch(image_format) {
        case MGL_IMAGE_FORMAT_ALPHA:        return MGL_TEXTURE_FORMAT_ALPHA;
        case MGL_IMAGE_FORMAT_GRAY:         return MGL_TEXTURE_FORMAT_GRAY;
        case MGL_IMAGE_FORMAT_GRAY_ALPHA:   return MGL_TEXTURE_FORMAT_GRAY_ALPHA;
        case MGL_IMAGE_FORMAT_RGB:          return MGL_TEXTURE_FORMAT_RGB;
        case MGL_IMAGE_FORMAT_RGBA:         return MGL_TEXTURE_FORMAT_RGBA;
    }
    return MGL_TEXTURE_FORMAT_RGBA;
}

void restore_current_texture(mgl_context *context) {
    if(current_texture) {
        context->gl.glBindTexture(GL_TEXTURE_2D, current_texture->id);
    } else {
        ensure_white_texture();
        context->gl.glBindTexture(GL_TEXTURE_2D, white_texture);
    }
}

void get_texture_size(unsigned int texture_id, int *width, int *height) {
    *width = 0;
    *height = 0;
    mgl_context *context = mgl_get_context();
    if(!context->gl.glBindTexture || !context->gl.glGetTexLevelParameteriv)
        return;
    context->gl.glBindTexture(GL_TEXTURE_2D, texture_id);
    context->gl.glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, width);
    context->gl.glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, height);
    restore_current_texture(context);
}

unsigned int vertex_buffer_usage_to_gl_usage(mgl_vertex_buffer_usage usage) {
    switch(usage) {
        case MGL_USAGE_STREAM:  return GL_STREAM_DRAW;
        case MGL_USAGE_DYNAMIC: return GL_DYNAMIC_DRAW;
        case MGL_USAGE_STATIC:  return GL_STATIC_DRAW;
    }
    return 0;
}

typedef struct {
    unsigned int id;
    mgl_shader_type shader_type;
} mgl_shader;

unsigned int shader_type_to_gl_shader_type(mgl_shader_type shader_type) {
    switch(shader_type) {
        case MGL_SHADER_VERTEX:    return GL_VERTEX_SHADER;
        case MGL_SHADER_FRAGMENT:  return GL_FRAGMENT_SHADER;
        case MGL_SHADER_GEOMETRY:  return GL_GEOMETRY_SHADER;
    }
    return 0;
}

void print_shader_compile_log(mgl_context *context, unsigned int shader_id, const char *prefix) {
    int log_length = 0;
    context->gl.glGetShaderiv(shader_id, GL_INFO_LOG_LENGTH, &log_length);
    if(log_length > 0) {
        char *log_str = (char*)malloc((size_t)log_length + 1);
        if(!log_str)
            return;
        log_str[0] = '\0';
        log_str[log_length] = '\0';
        context->gl.glGetShaderInfoLog(shader_id, log_length, NULL, log_str);
        fprintf(stderr, "%s: %s\n", prefix, log_str);
        free(log_str);
    }
}

void mgl_shader_unload(mgl_shader *self) {
    mgl_context *context = mgl_get_context();
    if(self->id && context->gl.glDeleteShader) {
        context->gl.glDeleteShader(self->id);
        self->id = 0;
    }
}

int mgl_shader_load_from_memory(mgl_shader *self, const unsigned char *shader_data, int shader_size, mgl_shader_type shader_type) {
    self->id = 0;
    self->shader_type = shader_type;

    mgl_context *context = mgl_get_context();
    if(!context->gl.glCreateShader)
        return -1;
    self->id = context->gl.glCreateShader(shader_type_to_gl_shader_type(shader_type));
    if(self->id == 0)
        return -1;

    const char *source = (const char*)shader_data;
    context->gl.glShaderSource(self->id, 1, &source, &shader_size);
    context->gl.glCompileShader(self->id);

    int compiled_successfully = GL_FALSE;
    context->gl.glGetShaderiv(self->id, GL_COMPILE_STATUS, &compiled_successfully);
    if(compiled_successfully == GL_FALSE) {
        print_shader_compile_log(context, self->id, "mgl error");
        mgl_shader_unload(self);
        return -1;
    }

    print_shader_compile_log(context, self->id, "mgl warning");
    return 0;
}

int mgl_shader_load_from_file(mgl_shader *self, const char *filepath, mgl_shader_type shader_type) {
    mgl_filedata filedata = {};
    if(mgl_load_file(filepath, &filedata, nullptr) != 0)
        return -1;
    if(filedata.size > 0x7FFFFFFFu) {
        mgl_filedata_free(&filedata);
        return -1;
    }
    const int result = mgl_shader_load_from_memory(self, filedata.data, (int)filedata.size, shader_type);
    mgl_filedata_free(&filedata);
    return result;
}

void print_link_log(mgl_context *context, unsigned int shader_id, const char *prefix) {
    int log_length = 0;
    context->gl.glGetProgramiv(shader_id, GL_INFO_LOG_LENGTH, &log_length);
    if(log_length > 0) {
        char *log_str = (char*)malloc((size_t)log_length + 1);
        if(!log_str)
            return;
        log_str[0] = '\0';
        log_str[log_length] = '\0';
        context->gl.glGetProgramInfoLog(shader_id, log_length, NULL, log_str);
        fprintf(stderr, "%s: %s\n", prefix, log_str);
        free(log_str);
    }
}

int set_shader_uniform(mgl_shader_program *self, const char *uniform_name, int components, float x, float y, float z, float w) {
    mgl_context *context = mgl_get_context();
    const int location = context->gl.glGetUniformLocation(self->id, uniform_name);
    if(location == -1) {
        fprintf(stderr, "mgl error: no uniform by the name %s was found in the shader\n", uniform_name);
        return -1;
    }
    context->gl.glUseProgram(self->id);
    switch(components) {
        case 1: context->gl.glUniform1f(location, x); break;
        case 2: context->gl.glUniform2f(location, x, y); break;
        case 3: context->gl.glUniform3f(location, x, y, z); break;
        case 4: context->gl.glUniform4f(location, x, y, z, w); break;
    }
    context->gl.glUseProgram(0);
    return 0;
}

} // namespace

extern "C" {

int mgl_texture_init(mgl_texture *self) {
    memset(self, 0, sizeof(*self));
    self->scale_type = MGL_TEXTURE_SCALE_LINEAR;
    self->owned = true;

    mgl_context *context = mgl_get_context();
    if(!context->gl.glGenTextures)
        return -1;
    context->gl.glGenTextures(1, &self->id);
    if(self->id == 0)
        return -1;

    int max_texture_size = 0;
    if(context->gl.glGetIntegerv)
        context->gl.glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_texture_size);
    if(max_texture_size <= 0)
        max_texture_size = 16384;
    self->max_width = max_texture_size;
    self->max_height = max_texture_size;
    return 0;
}

int mgl_texture_init_reference_existing_gl_texture(mgl_texture *self, unsigned int texture_id, mgl_texture_format format, const mgl_texture_reference_options *reference_options) {
    memset(self, 0, sizeof(*self));
    self->id = texture_id;
    self->format = format;
    self->pixel_coordinates = reference_options ? reference_options->pixel_coordinates : false;
    self->scale_type = reference_options ? reference_options->scale_type : MGL_TEXTURE_SCALE_LINEAR;
    self->owned = false;

    get_texture_size(self->id, &self->width, &self->height);

    int max_texture_size = 0;
    mgl_context *context = mgl_get_context();
    context->gl.glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_texture_size);
    if(max_texture_size <= 0)
        max_texture_size = 16384;
    self->max_width = max_texture_size;
    self->max_height = max_texture_size;
    return 0;
}

int mgl_texture_load_from_file(mgl_texture *self, const char *filepath, const mgl_texture_load_options *load_options) {
    mgl_image image = {};
    if(mgl_image_load_from_file(&image, filepath) != 0)
        return -1;
    const int result = mgl_texture_load_from_image(self, &image, load_options);
    mgl_image_unload(&image);
    return result;
}

int mgl_texture_load_from_image(mgl_texture *self, const mgl_image *image, const mgl_texture_load_options *load_options) {
    if(!image)
        return -1;
    return mgl_texture_load_from_memory(self, image->data, image->width, image->height, image->format, load_options);
}

int mgl_texture_load_from_memory(mgl_texture *self, const unsigned char *data, int width, int height, mgl_image_format format, const mgl_texture_load_options *load_options) {
    if(width < 0 || height < 0)
        return -1;
    if(width > self->max_width || height > self->max_height)
        return -1;

    mgl_context *context = mgl_get_context();
    self->width = width;
    self->height = height;
    self->format = image_format_to_texture_format(format);
    self->pixel_coordinates = load_options ? load_options->pixel_coordinates : false;
    self->scale_type = load_options ? load_options->scale_type : MGL_TEXTURE_SCALE_LINEAR;

    int opengl_texture_format = texture_format_to_opengl_format(self->format);
    if(load_options && load_options->compressed)
        opengl_texture_format = texture_format_to_compressed_opengl_format(self->format);

    context->gl.glBindTexture(GL_TEXTURE_2D, self->id);
    context->gl.glTexImage2D(GL_TEXTURE_2D, 0, opengl_texture_format, self->width, self->height, 0,
        texture_format_to_source_opengl_format(self->format), GL_UNSIGNED_BYTE, data);
    context->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    context->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    switch(self->scale_type) {
        default:
        case MGL_TEXTURE_SCALE_LINEAR: {
            context->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            context->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            break;
        }
        case MGL_TEXTURE_SCALE_NEAREST: {
            context->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            context->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            break;
        }
        case MGL_TEXTURE_SCALE_LINEAR_MIPMAP: {
            context->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            if(context->gl.glGenerateMipmap) {
                context->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
                context->gl.glGenerateMipmap(GL_TEXTURE_2D);
            } else {
                context->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            }
            break;
        }
    }
    restore_current_texture(context);

    return 0;
}

int mgl_texture_update(mgl_texture *self, const unsigned char *data, int offset_x, int offset_y, int width, int height, mgl_image_format format) {
    if(offset_x + width > self->width || offset_y + height > self->height)
        return -1;

    mgl_context *context = mgl_get_context();
    context->gl.glBindTexture(GL_TEXTURE_2D, self->id);
    const mgl_texture_format texture_format = image_format_to_texture_format(format);
    context->gl.glTexSubImage2D(GL_TEXTURE_2D, 0, offset_x, offset_y, width, height,
        texture_format_to_source_opengl_format(texture_format), GL_UNSIGNED_BYTE, data);
    if(self->scale_type == MGL_TEXTURE_SCALE_LINEAR_MIPMAP && context->gl.glGenerateMipmap)
        context->gl.glGenerateMipmap(GL_TEXTURE_2D);
    restore_current_texture(context);
    return 0;
}

int mgl_texture_resize(mgl_texture *self, int new_width, int new_height, const mgl_texture_load_options *load_options) {
    if(new_width == self->width && new_height == self->height)
        return 0;
    if(new_width < 0 || new_height < 0)
        return -1;
    if(new_width > self->max_width || new_height > self->max_height)
        return -1;

    self->width = new_width;
    self->height = new_height;

    const int opengl_texture_format = load_options && load_options->compressed
        ? texture_format_to_compressed_opengl_format(self->format)
        : texture_format_to_opengl_format(self->format);

    mgl_context *context = mgl_get_context();
    context->gl.glBindTexture(GL_TEXTURE_2D, self->id);
    context->gl.glTexImage2D(GL_TEXTURE_2D, 0, opengl_texture_format, self->width, self->height, 0,
        texture_format_to_source_opengl_format(self->format), GL_UNSIGNED_BYTE, nullptr);
    if(self->scale_type == MGL_TEXTURE_SCALE_LINEAR_MIPMAP && context->gl.glGenerateMipmap)
        context->gl.glGenerateMipmap(GL_TEXTURE_2D);
    restore_current_texture(context);
    return 0;
}

void mgl_texture_use(const mgl_texture *texture) {
    mgl_context *context = mgl_get_context();
    current_texture = texture;

    if(texture) {
        float matrix[16] = {
            1.0f, 0.0f, 0.0f, 0.0f,
            0.0f, 1.0f, 0.0f, 0.0f,
            0.0f, 0.0f, 1.0f, 0.0f,
            0.0f, 0.0f, 0.0f, 1.0f,
        };
        if(texture->pixel_coordinates && texture->width > 0 && texture->height > 0) {
            matrix[0] = 1.0f / (float)texture->width;
            matrix[5] = 1.0f / (float)texture->height;
        }
        context->gl.glMatrixMode(GL_TEXTURE);
        context->gl.glLoadMatrixf(matrix);
        context->gl.glMatrixMode(GL_MODELVIEW);
        context->gl.glBindTexture(GL_TEXTURE_2D, texture->id);
    } else {
        ensure_white_texture();
        context->gl.glMatrixMode(GL_TEXTURE);
        context->gl.glLoadIdentity();
        context->gl.glMatrixMode(GL_MODELVIEW);
        context->gl.glBindTexture(GL_TEXTURE_2D, white_texture);
    }
}

const mgl_texture* mgl_texture_current_texture(void) {
    return current_texture;
}

void mgl_texture_unload(mgl_texture *self) {
    if(!self->owned || self->id == 0)
        return;
    mgl_context *context = mgl_get_context();
    if(context->gl.glDeleteTextures) {
        context->gl.glDeleteTextures(1, &self->id);
        self->id = 0;
    }
}

void mgl_rectangle_draw(mgl_context *context, const mgl_rectangle *rect) {
    mgl_texture_use(nullptr);
    context->gl.glColor4ub(rect->color.r, rect->color.g, rect->color.b, rect->color.a);
    context->gl.glBegin(GL_QUADS);
        context->gl.glVertex3f(rect->position.x, rect->position.y, 0.0f);
        context->gl.glVertex3f(rect->position.x + rect->size.x, rect->position.y, 0.0f);
        context->gl.glVertex3f(rect->position.x + rect->size.x, rect->position.y + rect->size.y, 0.0f);
        context->gl.glVertex3f(rect->position.x, rect->position.y + rect->size.y, 0.0f);
    context->gl.glEnd();
}

void mgl_sprite_init(mgl_sprite *self, mgl_texture *texture) {
    self->texture = texture;
    self->color = mgl_color{255, 255, 255, 255};
    self->position = mgl_vec2f{0.0f, 0.0f};
    self->scale = mgl_vec2f{1.0f, 1.0f};
    self->origin = mgl_vec2f{0.0f, 0.0f};
    self->rotation = 0.0f;
}

void mgl_sprite_set_texture(mgl_sprite *self, mgl_texture *texture) { self->texture = texture; }
void mgl_sprite_set_position(mgl_sprite *self, mgl_vec2f position) { self->position = position; }
void mgl_sprite_set_color(mgl_sprite *self, mgl_color color) { self->color = color; }
void mgl_sprite_set_rotation(mgl_sprite *self, float degrees) { self->rotation = degrees; }
void mgl_sprite_set_origin(mgl_sprite *self, mgl_vec2f origin) { self->origin = origin; }

void mgl_sprite_set_size(mgl_sprite *self, mgl_vec2f size) {
    if(!self->texture || self->texture->width <= 0 || self->texture->height <= 0)
        return;
    self->scale.x = size.x / (float)self->texture->width;
    self->scale.y = size.y / (float)self->texture->height;
}

void mgl_sprite_set_width(mgl_sprite *self, float width) {
    if(!self->texture || self->texture->width <= 0)
        return;
    self->scale.x = width / (float)self->texture->width;
    self->scale.y = self->scale.x;
}

void mgl_sprite_set_height(mgl_sprite *self, float height) {
    if(!self->texture || self->texture->height <= 0)
        return;
    self->scale.y = height / (float)self->texture->height;
    self->scale.x = self->scale.y;
}

mgl_vec2f mgl_sprite_get_size(const mgl_sprite *self) {
    if(self->texture)
        return mgl_vec2f{(float)self->texture->width * self->scale.x, (float)self->texture->height * self->scale.y};
    return mgl_vec2f{0.0f, 0.0f};
}

void mgl_sprite_draw(mgl_context *context, mgl_sprite *sprite) {
    if(!sprite->texture || sprite->texture->width <= 0 || sprite->texture->height <= 0)
        return;

    float texture_right = 1.0f;
    float texture_bottom = 1.0f;
    if(sprite->texture->pixel_coordinates) {
        texture_right = (float)sprite->texture->width;
        texture_bottom = (float)sprite->texture->height;
    }

    context->gl.glColor4ub(sprite->color.r, sprite->color.g, sprite->color.b, sprite->color.a);
    mgl_texture_use(sprite->texture);
    context->gl.glTranslatef(sprite->position.x, sprite->position.y, 0.0f);
    context->gl.glRotatef(sprite->rotation, 0.0f, 0.0f, 1.0f);
    context->gl.glBegin(GL_QUADS);
        context->gl.glTexCoord2f(0.0f, 0.0f);
        context->gl.glVertex3f(-sprite->origin.x * sprite->scale.x, -sprite->origin.y * sprite->scale.y, 0.0f);
        context->gl.glTexCoord2f(texture_right, 0.0f);
        context->gl.glVertex3f((sprite->texture->width - sprite->origin.x) * sprite->scale.x, -sprite->origin.y * sprite->scale.y, 0.0f);
        context->gl.glTexCoord2f(texture_right, texture_bottom);
        context->gl.glVertex3f((sprite->texture->width - sprite->origin.x) * sprite->scale.x, (sprite->texture->height - sprite->origin.y) * sprite->scale.y, 0.0f);
        context->gl.glTexCoord2f(0.0f, texture_bottom);
        context->gl.glVertex3f(-sprite->origin.x * sprite->scale.x, (sprite->texture->height - sprite->origin.y) * sprite->scale.y, 0.0f);
    context->gl.glEnd();
    mgl_texture_use(nullptr);
    context->gl.glLoadIdentity();
}

int mgl_shader_program_init(mgl_shader_program *self) {
    self->id = 0;
    mgl_context *context = mgl_get_context();
    if(!context->gl.glCreateProgram)
        return -1;
    self->id = context->gl.glCreateProgram();
    return self->id ? 0 : -1;
}

void mgl_shader_program_deinit(mgl_shader_program *self) {
    mgl_context *context = mgl_get_context();
    if(self->id && context->gl.glDeleteProgram) {
        context->gl.glDeleteProgram(self->id);
        self->id = 0;
    }
}

int mgl_shader_program_add_shader_from_file(mgl_shader_program *self, const char *filepath, mgl_shader_type shader_type) {
    mgl_shader shader = {};
    if(mgl_shader_load_from_file(&shader, filepath, shader_type) != 0)
        return -1;
    mgl_get_context()->gl.glAttachShader(self->id, shader.id);
    mgl_shader_unload(&shader);
    return 0;
}

int mgl_shader_program_add_shader_from_memory(mgl_shader_program *self, const unsigned char *shader_data, int shader_size, mgl_shader_type shader_type) {
    mgl_shader shader = {};
    if(mgl_shader_load_from_memory(&shader, shader_data, shader_size, shader_type) != 0)
        return -1;
    mgl_get_context()->gl.glAttachShader(self->id, shader.id);
    mgl_shader_unload(&shader);
    return 0;
}

int mgl_shader_program_finalize(mgl_shader_program *self) {
    mgl_context *context = mgl_get_context();
    context->gl.glLinkProgram(self->id);
    int is_linked = GL_TRUE;
    context->gl.glGetProgramiv(self->id, GL_LINK_STATUS, &is_linked);
    if(is_linked == GL_FALSE) {
        print_link_log(context, self->id, "mgl error");
        return -1;
    }
    print_link_log(context, self->id, "mgl warning");
    return 0;
}

int mgl_shader_program_set_uniform_float(mgl_shader_program *self, const char *uniform_name, float value) {
    return set_shader_uniform(self, uniform_name, 1, value, 0.0f, 0.0f, 0.0f);
}

int mgl_shader_program_set_uniform_vec2f(mgl_shader_program *self, const char *uniform_name, mgl_vec2f value) {
    return set_shader_uniform(self, uniform_name, 2, value.x, value.y, 0.0f, 0.0f);
}

int mgl_shader_program_set_uniform_vec3f(mgl_shader_program *self, const char *uniform_name, mgl_vec3f value) {
    return set_shader_uniform(self, uniform_name, 3, value.x, value.y, value.z, 0.0f);
}

int mgl_shader_program_set_uniform_vec4f(mgl_shader_program *self, const char *uniform_name, mgl_vec4f value) {
    return set_shader_uniform(self, uniform_name, 4, value.x, value.y, value.z, value.w);
}

int mgl_shader_program_set_uniform_color(mgl_shader_program *self, const char *uniform_name, mgl_color color) {
    return mgl_shader_program_set_uniform_vec4f(self, uniform_name,
        mgl_vec4f{color.r / 255.0f, color.g / 255.0f, color.b / 255.0f, color.a / 255.0f});
}

void mgl_shader_program_use(mgl_shader_program *shader_program) {
    mgl_context *context = mgl_get_context();
    if(context->gl.glUseProgram)
        context->gl.glUseProgram(shader_program ? shader_program->id : 0);
}

void mgl_vertices_draw(mgl_context *context, const mgl_vertex *vertices, size_t vertex_count, mgl_primitive_type primitive_type, mgl_vec2f position) {
    if(vertex_count == 0)
        return;

    context->gl.glPushMatrix();
    if(!mgl_texture_current_texture()) {
        context->gl.glMatrixMode(GL_TEXTURE);
        context->gl.glLoadIdentity();
    }
    context->gl.glMatrixMode(GL_MODELVIEW);
    context->gl.glTranslatef(position.x, position.y, 0.0f);

    context->gl.glVertexPointer(2, GL_FLOAT, sizeof(mgl_vertex), (void*)&vertices[0].position);
    context->gl.glTexCoordPointer(2, GL_FLOAT, sizeof(mgl_vertex), (void*)&vertices[0].texcoords);
    context->gl.glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(mgl_vertex), (void*)&vertices[0].color);
    context->gl.glDrawArrays(mgl_primitive_type_to_gl_mode(primitive_type), 0, (int)vertex_count);

    context->gl.glPopMatrix();
}

void mgl_vertex_buffer_init(mgl_vertex_buffer *self) {
    self->id = 0;
    self->vertex_count = 0;
    self->primitive_type = (mgl_primitive_type)-1;
    self->usage = (mgl_vertex_buffer_usage)-1;
    self->position = mgl_vec2f{0.0f, 0.0f};
}

void mgl_vertex_buffer_deinit(mgl_vertex_buffer *self) {
    mgl_context *context = mgl_get_context();
    if(self->id) {
        context->gl.glDeleteBuffers(1, &self->id);
        self->id = 0;
    }
    self->vertex_count = 0;
    self->primitive_type = (mgl_primitive_type)0;
    self->usage = (mgl_vertex_buffer_usage)0;
}

void mgl_vertex_buffer_set_position(mgl_vertex_buffer *self, mgl_vec2f position) {
    self->position = position;
}

static void vertex_buffer_set_pointers(mgl_context *context) {
    context->gl.glVertexPointer(2, GL_FLOAT, sizeof(mgl_vertex), (void*)offsetof(mgl_vertex, position));
    context->gl.glTexCoordPointer(2, GL_FLOAT, sizeof(mgl_vertex), (void*)offsetof(mgl_vertex, texcoords));
    context->gl.glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(mgl_vertex), (void*)offsetof(mgl_vertex, color));
}

int mgl_vertex_buffer_update(mgl_vertex_buffer *self, const mgl_vertex *vertices, size_t vertex_count, mgl_primitive_type primitive_type, mgl_vertex_buffer_usage usage) {
    mgl_context *context = mgl_get_context();

    if(vertex_count == 0) {
        if(self->id && context->gl.glDeleteBuffers) {
            context->gl.glDeleteBuffers(1, &self->id);
            self->id = 0;
        }
        self->vertex_count = 0;
        self->primitive_type = primitive_type;
        self->usage = usage;
        return 0;
    }

    if(!context->gl.glGenBuffers || !context->gl.glBindBuffer || !context->gl.glBufferData)
        return -1;

    if(self->id == 0) {
        context->gl.glGenBuffers(1, &self->id);
        if(self->id == 0)
            return -1;
    }

    const bool resize = vertex_count != self->vertex_count || primitive_type != self->primitive_type || usage != self->usage;
    self->primitive_type = primitive_type;
    self->usage = usage;
    self->vertex_count = vertex_count;

    context->gl.glBindBuffer(GL_ARRAY_BUFFER, self->id);
    if(resize)
        context->gl.glBufferData(GL_ARRAY_BUFFER, (ssize_t)(sizeof(mgl_vertex) * vertex_count), vertices, vertex_buffer_usage_to_gl_usage(usage));
    else
        context->gl.glBufferSubData(GL_ARRAY_BUFFER, 0, (ssize_t)(sizeof(mgl_vertex) * vertex_count), vertices);
    context->gl.glBindBuffer(GL_ARRAY_BUFFER, 0);
    return 0;
}

void mgl_vertex_buffer_draw(mgl_context *context, mgl_vertex_buffer *vertex_buffer, const mgl_texture *texture) {
    if(vertex_buffer->vertex_count == 0 || vertex_buffer->id == 0)
        return;

    context->gl.glPushMatrix();
    context->gl.glTranslatef(vertex_buffer->position.x, vertex_buffer->position.y, 0.0f);
    mgl_texture_use(texture);
    context->gl.glBindBuffer(GL_ARRAY_BUFFER, vertex_buffer->id);
    vertex_buffer_set_pointers(context);
    context->gl.glDrawArrays(mgl_primitive_type_to_gl_mode(vertex_buffer->primitive_type), 0, (int)vertex_buffer->vertex_count);
    context->gl.glBindBuffer(GL_ARRAY_BUFFER, 0);
    mgl_texture_use(nullptr);
    context->gl.glPopMatrix();
}

}
