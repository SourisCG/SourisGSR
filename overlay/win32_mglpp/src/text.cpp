#include <mgl/graphics/text.h>

#include "text_engine.hpp"

#include <cmath>
#include <cstring>
#include <new>
#include <string>

using mglwin::TextLayout;

extern "C" {

void mgl_text_renderer_init(void) {
    /* The DirectWrite factory is created lazily by the first TextLayout. */
}

void mgl_text_renderer_deinit(void) {
    /* Process-wide DirectWrite objects are released from mgl_deinit. */
}

mgl_text_renderer* mgl_get_text_renderer(void) {
    static mgl_text_renderer renderer = {};
    return &renderer;
}

void mgl_text_init(mgl_text *self, const char *text, int text_len, const char *font_desc) {
    self->layout = nullptr;
    self->position = mgl_vec2f{0.0f, 0.0f};
    self->color = mgl_color{255, 255, 255, 255};

    TextLayout *layout = new (std::nothrow) TextLayout();
    if(!layout) {
        self->text_len = 0;
        return;
    }

    layout->set_font(font_desc);
    const int length = text_len >= 0 ? text_len : (text ? (int)strlen(text) : 0);
    layout->set_text(std::string(text ? text : "", (size_t)length));
    self->text_len = layout->byte_length();
    self->layout = (mgl_text_layout *)layout;
}

void mgl_text_deinit(mgl_text *self) {
    delete (TextLayout *)self->layout;
    self->layout = nullptr;
    self->text_len = 0;
}

void mgl_text_copy(const mgl_text *self, mgl_text *destination) {
    destination->layout = nullptr;
    destination->text_len = self->text_len;
    destination->position = self->position;
    destination->color = self->color;

    if(!self->layout)
        return;

    TextLayout *copy = new (std::nothrow) TextLayout(*(const TextLayout *)self->layout);
    if(copy)
        destination->layout = (mgl_text_layout *)copy;
}

int mgl_text_get_font_size_from_font_description(const char *font_desc) {
    return TextLayout::parse_font_size_px(font_desc);
}

bool mgl_text_get_default_font_name(char *font_name_buffer, size_t len) {
    return TextLayout::default_font_name(font_name_buffer, len);
}

void mgl_text_set_string(mgl_text *self, const char *text, int text_len) {
    TextLayout *layout = (TextLayout *)self->layout;
    if(!layout)
        return;
    const int length = text_len >= 0 ? text_len : (text ? (int)strlen(text) : 0);
    layout->set_text(std::string(text ? text : "", (size_t)length));
    self->text_len = layout->byte_length();
}

const char* mgl_text_get_string(const mgl_text *self, int *length) {
    const TextLayout *layout = (const TextLayout *)self->layout;
    if(!layout) {
        if(length)
            *length = 0;
        return "";
    }
    if(length)
        *length = layout->byte_length();
    return layout->text().c_str();
}

int mgl_text_get_font_size(const mgl_text *self) {
    const TextLayout *layout = (const TextLayout *)self->layout;
    return layout ? layout->font_size_px() : 0;
}

void mgl_text_set_wrap_width(mgl_text *self, int wrap_width) {
    TextLayout *layout = (TextLayout *)self->layout;
    if(layout)
        layout->set_wrap_width(wrap_width);
}

void mgl_text_set_max_rows(mgl_text *self, int max_rows) {
    TextLayout *layout = (TextLayout *)self->layout;
    if(layout)
        layout->set_max_rows(max_rows);
}

void mgl_text_set_position(mgl_text *self, mgl_vec2f position) {
    self->position = position;
}

mgl_vec2f mgl_text_get_position(const mgl_text *self) {
    return self->position;
}

void mgl_text_set_color(mgl_text *self, mgl_color color) {
    self->color = color;
}

mgl_color mgl_text_get_color(const mgl_text *self) {
    return self->color;
}

mgl_vec2i mgl_text_get_size(const mgl_text *self) {
    const TextLayout *layout = (const TextLayout *)self->layout;
    if(!layout)
        return mgl_vec2i{0, 0};
    return mgl_vec2i{layout->width(), layout->height()};
}

mgl_vec2f mgl_text_find_character_pos(const mgl_text *self, int index) {
    const TextLayout *layout = (const TextLayout *)self->layout;
    if(!layout)
        return self->position;

    index = index < 0 ? 0 : index;
    if(index > layout->byte_length())
        index = layout->byte_length();

    const int byte_index = layout->codepoint_to_byte(index);

    int x = 0;
    int y = 0;
    int height = 0;
    if(!layout->cursor_rect(byte_index, false, &x, &y, &height)) {
        return self->position;
    }

    return mgl_vec2f{self->position.x + (float)x, self->position.y + (float)y};
}

mgl_index_codepoint_pair mgl_text_find_closest_caret_index_by_position(const mgl_text *self, mgl_vec2f position) {
    mgl_index_codepoint_pair result = {};
    result.pos = position;

    const TextLayout *layout = (const TextLayout *)self->layout;
    if(!layout)
        return result;

    const int local_x = (int)std::lround(position.x - self->position.x);
    const int local_y = (int)std::lround(position.y - self->position.y);

    int byte_index = 0;
    int trailing = 0;
    if(layout->xy_to_index(local_x, local_y, &byte_index, &trailing)) {
        result.byte_index = byte_index;
        result.codepoint_index = layout->byte_to_codepoint(byte_index);
    }
    return result;
}

void mgl_text_draw(mgl_text *self) {
    TextLayout *layout = (TextLayout *)self->layout;
    if(!layout)
        return;
    layout->draw(self->position.x, self->position.y, self->color);
}

}
