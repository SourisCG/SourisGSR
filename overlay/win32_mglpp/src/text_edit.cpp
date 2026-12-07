#include <mgl/graphics/text_edit.h>
#include <mgl/window/window.h>
#include <mgl/window/event.h>
#include <mgl/window/key.h>
#include <mgl/window/mouse_button.h>
#include <mgl/mgl.h>
#include <mgl/system/utf8.h>

#include "text_engine.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <new>
#include <string>
#include <vector>

using mglwin::TextLayout;

namespace {

std::string &real_buffer(mgl_text_edit *editor) {
    return *(std::string *)editor->buffer;
}

const std::string &real_buffer(const mgl_text_edit *editor) {
    return *(const std::string *)editor->buffer;
}

std::string *display_buffer(mgl_text_edit *editor) {
    return (std::string *)editor->display_buffer;
}

TextLayout *text_layout(mgl_text_edit *editor) {
    return (TextLayout *)editor->layout;
}

const TextLayout *text_layout(const mgl_text_edit *editor) {
    return (const TextLayout *)editor->layout;
}

const std::string &layout_text(const mgl_text_edit *editor) {
    if(editor->masked) {
        const std::string *display = (const std::string *)editor->display_buffer;
        if(display)
            return *display;
    }
    return real_buffer(editor);
}

int layout_len(const mgl_text_edit *editor) {
    return (int)layout_text(editor).size();
}

int mask_byte_len(const mgl_text_edit *editor) {
    char buf[8] = {};
    uint32_t value = editor->mask_char ? editor->mask_char : '*';
    const size_t len = mgl_utf32_to_utf8(&value, 1, (unsigned char *)buf, sizeof(buf));
    return len > 0 ? (int)len : 1;
}

int real_to_layout_byte(const mgl_text_edit *editor, int real_byte) {
    if(!editor->masked)
        return real_byte;
    const std::string &text = real_buffer(editor);
    real_byte = std::clamp(real_byte, 0, (int)text.size());
    const int codepoints = (int)mgl_byte_index_to_utf8_index((const unsigned char *)text.data(), text.size(), (size_t)real_byte);
    return codepoints * mask_byte_len(editor);
}

int layout_to_real_byte(const mgl_text_edit *editor, int layout_byte) {
    if(!editor->masked)
        return layout_byte;
    const int mask_len = std::max(1, mask_byte_len(editor));
    const int codepoints = layout_byte / mask_len;
    const std::string &text = real_buffer(editor);
    return (int)mgl_utf8_index_to_byte_index((const unsigned char *)text.data(), text.size(), (size_t)codepoints);
}

void rebuild_display_buffer(mgl_text_edit *editor) {
    std::string *display = display_buffer(editor);
    if(!display) {
        display = new (std::nothrow) std::string();
        editor->display_buffer = display;
        if(!display)
            return;
    }

    char mask_utf8[8] = {};
    uint32_t value = editor->mask_char ? editor->mask_char : '*';
    size_t mask_len = mgl_utf32_to_utf8(&value, 1, (unsigned char *)mask_utf8, sizeof(mask_utf8));
    if(mask_len == 0) {
        mask_utf8[0] = '*';
        mask_len = 1;
    }

    const std::string &text = real_buffer(editor);
    size_t codepoints = 0;
    for(size_t i = 0; i < text.size();) {
        uint32_t codepoint;
        size_t length;
        if(!mgl_utf8_decode((const unsigned char *)text.data() + i, text.size() - i, &codepoint, &length))
            length = 1;
        ++codepoints;
        i += length;
    }

    display->clear();
    display->reserve(codepoints * mask_len);
    for(size_t i = 0; i < codepoints; ++i)
        display->append(mask_utf8, mask_len);
}

int utf8_next(const std::string &text, int byte_pos, int byte_len) {
    if(byte_pos >= byte_len)
        return byte_len;
    uint32_t codepoint;
    size_t length = 1;
    if(!mgl_utf8_decode((const unsigned char *)text.data() + byte_pos, (size_t)(byte_len - byte_pos), &codepoint, &length))
        length = 1;
    return std::min(byte_len, byte_pos + (int)length);
}

int utf8_prev(const std::string &text, int byte_pos) {
    if(byte_pos <= 0)
        return 0;
    return (int)mgl_utf8_get_start_of_codepoint((const unsigned char *)text.data(), text.size(), (size_t)byte_pos - 1);
}

bool is_space_codepoint(uint32_t codepoint) {
    if(codepoint <= 0xFFFF)
        return std::iswspace((wint_t)codepoint) != 0;
    return codepoint == 0x3000;
}

bool is_space_at(const std::string &text, int byte_pos, int byte_len) {
    if(byte_pos < 0 || byte_pos >= byte_len)
        return false;
    uint32_t codepoint = 0;
    size_t length = 1;
    if(!mgl_utf8_decode((const unsigned char *)text.data() + byte_pos, (size_t)(byte_len - byte_pos), &codepoint, &length))
        return false;
    return is_space_codepoint(codepoint);
}

bool is_word_codepoint(uint32_t codepoint) {
    if(codepoint == '_')
        return true;
    if(codepoint <= 0xFFFF) {
        const wchar_t wch = (wchar_t)codepoint;
        WORD type = 0;
        if(GetStringTypeW(CT_CTYPE1, &wch, 1, &type))
            return (type & (C1_ALPHA | C1_DIGIT)) != 0;
    }
    return codepoint > 0xFFFF;
}

bool is_word_at(const std::string &text, int byte_pos, int byte_len) {
    if(byte_pos < 0 || byte_pos >= byte_len)
        return false;
    uint32_t codepoint = 0;
    size_t length = 1;
    if(!mgl_utf8_decode((const unsigned char *)text.data() + byte_pos, (size_t)(byte_len - byte_pos), &codepoint, &length))
        return false;
    return is_word_codepoint(codepoint);
}

bool get_ordered_selection(const mgl_text_edit *editor, int *lo, int *hi) {
    if(editor->sel_byte < 0 || editor->sel_byte == editor->caret_byte)
        return false;
    *lo = std::min(editor->caret_byte, editor->sel_byte);
    *hi = std::max(editor->caret_byte, editor->sel_byte);
    return true;
}

void begin_selection_move(mgl_text_edit *editor, bool extend_selection) {
    if(!extend_selection)
        editor->sel_byte = -1;
    else if(editor->sel_byte < 0)
        editor->sel_byte = editor->caret_byte;
}

void commit_buffer_edit(mgl_text_edit *editor, int real_pos) {
    if(editor->masked)
        rebuild_display_buffer(editor);
    editor->caret_byte = real_to_layout_byte(editor, real_pos);
    editor->prefer_prev_line = false;
    editor->sel_byte = -1;
    editor->goal_x_pu = -1;
    editor->dirty = true;
}

int consume_selection(mgl_text_edit *editor) {
    int lo = 0;
    int hi = 0;
    if(get_ordered_selection(editor, &lo, &hi)) {
        const int real_lo = layout_to_real_byte(editor, lo);
        const int real_hi = layout_to_real_byte(editor, hi);
        std::string &text = real_buffer(editor);
        if(real_hi > real_lo && real_hi <= (int)text.size())
            text.erase((size_t)real_lo, (size_t)(real_hi - real_lo));
        editor->sel_byte = -1;
        return real_lo;
    }
    return layout_to_real_byte(editor, editor->caret_byte);
}

int filter_number_chars(const char *src, size_t src_len, bool allow_negative, bool allow_decimal_point,
                        char *dst, size_t dst_size) {
    if(dst_size == 0)
        return 0;
    size_t out = 0;
    bool has_minus = false;
    bool has_decimal_point = false;
    for(size_t i = 0; i < src_len && out + 1 < dst_size; i++) {
        const char c = src[i];
        if(c == '-' && !has_minus && out == 0 && allow_negative) {
            dst[out++] = c;
            has_minus = true;
        } else if(c == '.' && !has_decimal_point && allow_decimal_point) {
            dst[out++] = c;
            has_decimal_point = true;
        } else if(c >= '0' && c <= '9') {
            dst[out++] = c;
        }
    }
    dst[out] = '\0';
    return (int)out;
}

int format_number(double value, int max_decimals, char out_buf[32]) {
    int len = snprintf(out_buf, 32, "%.*f", max_decimals, value);
    if(len < 0 || len >= 32) {
        out_buf[0] = '\0';
        return 0;
    }
    if(max_decimals > 0) {
        while(len > 0 && out_buf[len - 1] == '0')
            out_buf[--len] = '\0';
        if(len > 0 && out_buf[len - 1] == '.')
            out_buf[--len] = '\0';
    }
    if(strcmp(out_buf, "-0") == 0)
        len = snprintf(out_buf, 32, "0");
    return len;
}

bool parse_and_clamp_number(const char *text, double min_val, double max_val, double *value) {
    char *end = nullptr;
    *value = strtod(text, &end);
    if(end == text)
        return false;
    *value = std::clamp(*value, min_val, max_val);
    return true;
}

int filter_and_clamp_number(const mgl_text_edit *editor, const char *text, char out_buf[32]) {
    int out = filter_number_chars(text, strlen(text), editor->num_min < 0, editor->num_max_decimals > 0, out_buf, 32);
    double value = 0.0;
    if(parse_and_clamp_number(out_buf, editor->num_min, editor->num_max, &value))
        out = format_number(value, editor->num_max_decimals, out_buf);
    return out;
}

int effective_wrap_width(const mgl_text_edit *editor) {
    if(editor->single_paragraph_mode)
        return 0;
    if(editor->wrap_width <= 0)
        return 0;
    return std::max(1, editor->wrap_width - editor->margin_left - editor->margin_right);
}

void refresh_layout_width(mgl_text_edit *editor) {
    TextLayout *layout = text_layout(editor);
    if(!layout)
        return;
    layout->set_wrap_width(effective_wrap_width(editor));
}

void set_line_end(mgl_text_edit *editor, int line_index) {
    TextLayout *layout = text_layout(editor);
    if(!layout)
        return;
    const int line_count = layout->line_count();
    if(line_index >= line_count - 1) {
        editor->caret_byte = (int)layout_text(editor).size();
        editor->prefer_prev_line = false;
        return;
    }

    const int visible_end = layout->line_end_byte(line_index);
    const int next_start = layout->line_start_byte(line_index + 1);
    const std::string &text = layout_text(editor);
    const bool soft_wrap_boundary = visible_end == next_start && visible_end > 0 &&
        !is_space_at(text, utf8_prev(text, visible_end), (int)text.size());

    editor->caret_byte = visible_end;
    editor->prefer_prev_line = soft_wrap_boundary;
}

void update_scroll(mgl_text_edit *editor) {
    if(!editor->single_paragraph_mode || editor->wrap_width <= 0)
        return;
    TextLayout *layout = text_layout(editor);
    if(!layout)
        return;

    const int visible_width = std::max(0, editor->wrap_width - editor->margin_left - editor->margin_right);
    int caret_x = 0;
    int caret_y = 0;
    int caret_h = 0;
    if(editor->prefer_prev_line && editor->caret_byte > 0) {
        const int prev = utf8_prev(layout_text(editor), editor->caret_byte);
        layout->cursor_rect(prev, true, &caret_x, &caret_y, &caret_h);
    } else {
        layout->cursor_rect(editor->caret_byte, false, &caret_x, &caret_y, &caret_h);
    }

    if(caret_x < editor->scroll_x)
        editor->scroll_x = caret_x;
    else if(caret_x + 2 > editor->scroll_x + visible_width)
        editor->scroll_x = caret_x + 2 - visible_width;
    if(editor->scroll_x < 0)
        editor->scroll_x = 0;
}

int word_start_left(const std::string &text, int byte_pos, int byte_len) {
    int pos = utf8_prev(text, std::min(byte_pos, byte_len));
    while(pos > 0 && !is_word_at(text, pos, byte_len))
        pos = utf8_prev(text, pos);
    while(pos > 0) {
        const int prev = utf8_prev(text, pos);
        if(!is_word_at(text, prev, byte_len))
            break;
        pos = prev;
    }
    return pos;
}

int word_end_right(const std::string &text, int byte_pos, int byte_len) {
    int pos = std::clamp(byte_pos, 0, byte_len);
    while(pos < byte_len && !is_word_at(text, pos, byte_len))
        pos = utf8_next(text, pos, byte_len);
    while(pos < byte_len && is_word_at(text, pos, byte_len))
        pos = utf8_next(text, pos, byte_len);
    return pos;
}

} // namespace

extern "C" {

int mgl_text_edit_len(const mgl_text_edit *editor) {
    return editor->buffer ? (int)real_buffer(editor).size() : 0;
}

const char* mgl_text_edit_text(const mgl_text_edit *editor) {
    return editor->buffer ? real_buffer(editor).c_str() : "";
}

void mgl_text_edit_init(mgl_text_edit *editor, const char *font_str, int wrap_width) {
    memset(editor, 0, sizeof(*editor));

    editor->buffer = new (std::nothrow) std::string();
    if(!editor->buffer)
        return;
    editor->display_buffer = nullptr;

    TextLayout *layout = new (std::nothrow) TextLayout();
    if(!layout)
        return;
    layout->set_font(font_str);
    layout->set_wrap_width(std::max(0, wrap_width));
    editor->layout = (mgl_text_layout *)layout;

    editor->font_desc = nullptr;
    editor->wrap_width = wrap_width;
    editor->caret_byte = 0;
    editor->prefer_prev_line = false;
    editor->sel_byte = -1;
    editor->goal_x_pu = -1;
    editor->dirty = false;
    editor->scroll_x = 0;
    editor->single_paragraph_mode = false;
    mgl_clock_init(&editor->caret_timer);
    editor->caret_blink_time_seconds = 0.0;
    editor->position = mgl_vec2f{0.0f, 0.0f};
    editor->mouse_dragging = false;
    editor->focused = false;
    editor->number_mode = false;
    editor->num_min = 0.0;
    editor->num_max = 0.0;
    editor->num_max_decimals = 0;
    editor->mask_char = '*';
    editor->masked = false;
    editor->margin_left = 0;
    editor->margin_top = 0;
    editor->margin_right = 0;
    editor->margin_bottom = 0;
}

void mgl_text_edit_deinit(mgl_text_edit *editor) {
    delete (TextLayout *)editor->layout;
    editor->layout = nullptr;

    delete (std::string *)editor->buffer;
    editor->buffer = nullptr;

    delete (std::string *)editor->display_buffer;
    editor->display_buffer = nullptr;

    editor->font_desc = nullptr;
    memset(editor, 0, sizeof(*editor));
}

void mgl_text_edit_sync(mgl_text_edit *editor) {
    if(!editor->dirty)
        return;
    TextLayout *layout = text_layout(editor);
    if(!layout)
        return;
    layout->set_wrap_width(effective_wrap_width(editor));
    layout->set_text(layout_text(editor));
    editor->dirty = false;
}

void mgl_text_edit_set_single_paragraph_mode(mgl_text_edit *editor, bool setting) {
    editor->single_paragraph_mode = setting;
    refresh_layout_width(editor);
    editor->scroll_x = 0;
    editor->caret_byte = 0;
    editor->prefer_prev_line = false;
    editor->sel_byte = -1;
    editor->goal_x_pu = -1;
}

void mgl_text_edit_set_number_mode(mgl_text_edit *editor, bool enabled, double min_val, double max_val) {
    editor->number_mode = enabled;
    editor->num_min = min_val;
    editor->num_max = max_val;
}

void mgl_text_edit_set_number_max_decimals(mgl_text_edit *editor, int max_decimals) {
    editor->num_max_decimals = max_decimals > 0 ? max_decimals : 0;
}

void mgl_text_edit_clamp_number(mgl_text_edit *editor) {
    if(!editor->number_mode)
        return;
    const char *text = mgl_text_edit_text(editor);
    double value = 0.0;
    if(!parse_and_clamp_number(text, editor->num_min, editor->num_max, &value))
        return;
    char buf[32];
    format_number(value, editor->num_max_decimals, buf);
    if(strcmp(buf, text) != 0)
        mgl_text_edit_set_text(editor, buf);
}

void mgl_text_edit_set_mask_char(mgl_text_edit *editor, uint32_t mask_char) {
    if(mask_char == 0)
        mask_char = '*';
    if(editor->mask_char == mask_char)
        return;
    editor->mask_char = mask_char;
    if(editor->masked) {
        const int real_caret = layout_to_real_byte(editor, editor->caret_byte);
        const int real_sel = editor->sel_byte >= 0 ? layout_to_real_byte(editor, editor->sel_byte) : -1;
        rebuild_display_buffer(editor);
        editor->caret_byte = real_to_layout_byte(editor, real_caret);
        editor->sel_byte = real_sel >= 0 ? real_to_layout_byte(editor, real_sel) : -1;
        editor->dirty = true;
    }
}

void mgl_text_edit_set_masked(mgl_text_edit *editor, bool masked) {
    if(editor->masked == masked)
        return;

    const int real_caret = layout_to_real_byte(editor, editor->caret_byte);
    const int real_sel = editor->sel_byte >= 0 ? layout_to_real_byte(editor, editor->sel_byte) : -1;

    editor->masked = masked;
    if(masked)
        rebuild_display_buffer(editor);

    editor->caret_byte = real_to_layout_byte(editor, real_caret);
    editor->sel_byte = real_sel >= 0 ? real_to_layout_byte(editor, real_sel) : -1;
    editor->prefer_prev_line = false;
    editor->goal_x_pu = -1;
    editor->scroll_x = 0;
    editor->dirty = true;
}

bool mgl_text_edit_is_masked(const mgl_text_edit *editor) {
    return editor->masked;
}

void mgl_text_edit_set_text(mgl_text_edit *editor, const char *text) {
    if(!editor->buffer)
        return;

    char filtered[32] = {};
    int len = 0;
    if(editor->number_mode) {
        len = filter_and_clamp_number(editor, text ? text : "", filtered);
        text = filtered;
    } else {
        len = text ? (int)strlen(text) : 0;
    }

    std::string &buffer = real_buffer(editor);
    buffer.assign(text ? text : "", (size_t)len);
    commit_buffer_edit(editor, len);
}

void mgl_text_edit_insert(mgl_text_edit *editor, const char *str, int len) {
    if(!editor->buffer || !str)
        return;
    len = len >= 0 ? len : (int)strlen(str);
    if(len == 0)
        return;

    int real_caret = consume_selection(editor);
    std::string &buffer = real_buffer(editor);
    real_caret = std::clamp(real_caret, 0, (int)buffer.size());
    buffer.insert((size_t)real_caret, str, (size_t)len);
    commit_buffer_edit(editor, real_caret + len);
}

void mgl_text_edit_delete(mgl_text_edit *editor, int direction, int count) {
    if(!editor->buffer)
        return;

    int lo = 0;
    int hi = 0;
    if(get_ordered_selection(editor, &lo, &hi)) {
        const int real_lo = layout_to_real_byte(editor, lo);
        const int real_hi = layout_to_real_byte(editor, hi);
        std::string &buffer = real_buffer(editor);
        if(real_hi > real_lo && real_hi <= (int)buffer.size())
            buffer.erase((size_t)real_lo, (size_t)(real_hi - real_lo));
        commit_buffer_edit(editor, real_lo);
        return;
    }

    int real_caret = layout_to_real_byte(editor, editor->caret_byte);
    std::string &buffer = real_buffer(editor);
    const int real_len = (int)buffer.size();
    real_caret = std::clamp(real_caret, 0, real_len);

    if(direction < 0) {
        if(real_caret <= 0)
            return;
        int start = real_caret;
        for(int i = 0; i < count && start > 0; ++i)
            start = utf8_prev(buffer, start);
        buffer.erase((size_t)start, (size_t)(real_caret - start));
        real_caret = start;
    } else {
        if(real_caret >= real_len)
            return;
        int end = real_caret;
        for(int i = 0; i < count && end < real_len; ++i)
            end = utf8_next(buffer, end, real_len);
        buffer.erase((size_t)real_caret, (size_t)(end - real_caret));
    }

    commit_buffer_edit(editor, real_caret);
}

mgl_range mgl_text_edit_get_selection(const mgl_text_edit *editor) {
    int lo = 0;
    int hi = 0;
    if(!get_ordered_selection(editor, &lo, &hi))
        return mgl_range{0, 0};
    const int real_lo = layout_to_real_byte(editor, lo);
    const int real_hi = layout_to_real_byte(editor, hi);
    return mgl_range{real_lo, real_hi - real_lo};
}

void mgl_text_edit_move_left(mgl_text_edit *editor, bool extend_selection) {
    mgl_text_edit_sync(editor);
    begin_selection_move(editor, extend_selection);

    const int text_len = layout_len(editor);
    if(editor->caret_byte <= 0)
        return;

    editor->caret_byte = utf8_prev(layout_text(editor), std::min(editor->caret_byte, text_len));
    editor->prefer_prev_line = false;
    editor->goal_x_pu = -1;
}

void mgl_text_edit_move_right(mgl_text_edit *editor, bool extend_selection) {
    mgl_text_edit_sync(editor);
    begin_selection_move(editor, extend_selection);

    const int text_len = layout_len(editor);
    if(editor->caret_byte >= text_len)
        return;

    if(editor->prefer_prev_line) {
        editor->prefer_prev_line = false;
        editor->goal_x_pu = -1;
        return;
    }

    TextLayout *layout = text_layout(editor);
    const int old = editor->caret_byte;
    const int next = utf8_next(layout_text(editor), old, text_len);
    editor->caret_byte = std::clamp(next, 0, text_len);
    editor->prefer_prev_line = false;

    if(layout) {
        const int old_line = layout->line_index_for_byte(old, false);
        const int new_line = layout->line_index_for_byte(editor->caret_byte, false);
        if(new_line != old_line && !is_space_at(layout_text(editor), old, text_len))
            editor->prefer_prev_line = true;
    }
    editor->goal_x_pu = -1;
}

void mgl_text_edit_move_word_left(mgl_text_edit *editor, bool extend_selection) {
    mgl_text_edit_sync(editor);
    begin_selection_move(editor, extend_selection);

    if(editor->caret_byte <= 0)
        return;

    editor->caret_byte = word_start_left(layout_text(editor), editor->caret_byte, layout_len(editor));
    editor->prefer_prev_line = false;
    editor->goal_x_pu = -1;
}

void mgl_text_edit_move_word_right(mgl_text_edit *editor, bool extend_selection) {
    mgl_text_edit_sync(editor);
    begin_selection_move(editor, extend_selection);

    TextLayout *layout = text_layout(editor);
    const int text_len = layout_len(editor);
    if(editor->caret_byte >= text_len)
        return;

    const int start = editor->caret_byte;
    const int target = word_end_right(layout_text(editor), start, text_len);
    if(!layout) {
        editor->caret_byte = target;
        editor->prefer_prev_line = false;
        editor->goal_x_pu = -1;
        return;
    }

    const int start_line = layout->line_index_for_byte(start, false);
    const int target_line = layout->line_index_for_byte(target, false);
    if(target_line != start_line) {
        set_line_end(editor, start_line);
    } else {
        editor->caret_byte = target;
        editor->prefer_prev_line = false;
    }
    editor->goal_x_pu = -1;
}

void mgl_text_edit_delete_word(mgl_text_edit *editor, int direction) {
    int lo = 0;
    int hi = 0;
    if(get_ordered_selection(editor, &lo, &hi)) {
        mgl_text_edit_delete(editor, direction, 1);
        return;
    }

    mgl_text_edit_sync(editor);
    const std::string &layout_str = layout_text(editor);
    const int text_len = (int)layout_str.size();
    int lo_layout = editor->caret_byte;
    int hi_layout = editor->caret_byte;
    if(direction < 0)
        lo_layout = word_start_left(layout_str, editor->caret_byte, text_len);
    else
        hi_layout = word_end_right(layout_str, editor->caret_byte, text_len);

    if(lo_layout == hi_layout)
        return;

    const int real_lo = layout_to_real_byte(editor, lo_layout);
    const int real_hi = layout_to_real_byte(editor, hi_layout);
    std::string &buffer = real_buffer(editor);
    if(real_hi > real_lo && real_hi <= (int)buffer.size())
        buffer.erase((size_t)real_lo, (size_t)(real_hi - real_lo));
    commit_buffer_edit(editor, real_lo);
}

void mgl_text_edit_move_vertical(mgl_text_edit *editor, int direction, bool extend_selection) {
    mgl_text_edit_sync(editor);
    TextLayout *layout = text_layout(editor);
    if(!layout)
        return;
    begin_selection_move(editor, extend_selection);

    if(editor->goal_x_pu < 0) {
        int x = 0;
        int y = 0;
        int h = 0;
        if(editor->prefer_prev_line && editor->caret_byte > 0) {
            const int prev = utf8_prev(layout_text(editor), editor->caret_byte);
            layout->cursor_rect(prev, true, &x, &y, &h);
        } else {
            layout->cursor_rect(editor->caret_byte, false, &x, &y, &h);
        }
        editor->goal_x_pu = x;
    }

    const int current_line = layout->line_index_for_byte(editor->caret_byte, editor->prefer_prev_line);
    const int target_line = current_line + direction;
    if(target_line < 0) {
        editor->caret_byte = 0;
        editor->prefer_prev_line = false;
        return;
    }
    if(target_line >= layout->line_count()) {
        editor->caret_byte = layout->byte_length();
        editor->prefer_prev_line = false;
        return;
    }

    const int target_y = (int)std::lround(layout->line_top(target_line) + layout->line_height_at(target_line) * 0.5f);
    int new_byte = 0;
    int trailing = 0;
    layout->xy_to_index(editor->goal_x_pu, target_y, &new_byte, &trailing);
    editor->caret_byte = std::clamp(new_byte, 0, layout->byte_length());
    editor->prefer_prev_line = false;
}

void mgl_text_edit_move_home(mgl_text_edit *editor, bool extend_selection) {
    mgl_text_edit_sync(editor);
    TextLayout *layout = text_layout(editor);
    if(!layout)
        return;
    begin_selection_move(editor, extend_selection);

    const int line = layout->line_index_for_byte(editor->caret_byte, editor->prefer_prev_line);
    editor->caret_byte = layout->line_start_byte(line);
    editor->prefer_prev_line = false;
    editor->goal_x_pu = -1;
}

void mgl_text_edit_move_end(mgl_text_edit *editor, bool extend_selection) {
    mgl_text_edit_sync(editor);
    TextLayout *layout = text_layout(editor);
    if(!layout)
        return;
    begin_selection_move(editor, extend_selection);

    const int line = layout->line_index_for_byte(editor->caret_byte, editor->prefer_prev_line);
    set_line_end(editor, line);
    editor->goal_x_pu = -1;
}

void mgl_text_edit_set_caret_from_mouse(mgl_text_edit *editor, int mouse_x, int mouse_y, bool extend_selection) {
    mgl_text_edit_sync(editor);
    TextLayout *layout = text_layout(editor);
    if(!layout)
        return;
    begin_selection_move(editor, extend_selection);

    const bool scrollable = editor->single_paragraph_mode && editor->wrap_width > 0;
    const int scroll = scrollable ? editor->scroll_x : 0;
    int inner_x = mouse_x - editor->margin_left + scroll;
    int inner_y = mouse_y - editor->margin_top;
    if(inner_x < 0)
        inner_x = 0;
    if(inner_y < 0)
        inner_y = 0;

    int byte_index = 0;
    int trailing = 0;
    layout->xy_to_index(inner_x, inner_y, &byte_index, &trailing);
    editor->caret_byte = std::clamp(byte_index, 0, layout->byte_length());
    editor->prefer_prev_line = false;
    editor->goal_x_pu = -1;
}

bool mgl_text_edit_is_focused(const mgl_text_edit *editor) {
    return editor->focused;
}

void mgl_text_edit_set_focused(mgl_text_edit *editor, bool focused) {
    editor->focused = focused;
    if(focused) {
        editor->caret_blink_time_seconds = mgl_clock_get_elapsed_time_seconds(&editor->caret_timer);
        return;
    }

    editor->sel_byte = -1;
    editor->mouse_dragging = false;
    mgl_text_edit_clamp_number(editor);
    if(editor->single_paragraph_mode && editor->wrap_width > 0) {
        const mgl_vec2i size = mgl_text_edit_get_size(editor, false);
        if(size.x <= editor->wrap_width)
            editor->scroll_x = 0;
    }
}

void mgl_text_edit_draw(mgl_text_edit *editor, mgl_color color) {
    mgl_text_edit_sync(editor);
    TextLayout *layout = text_layout(editor);
    if(!layout)
        return;

    update_scroll(editor);

    const bool scrollable = editor->single_paragraph_mode && editor->wrap_width > 0;
    const float origin_x = editor->position.x + (float)editor->margin_left - (scrollable ? (float)editor->scroll_x : 0.0f);
    const float origin_y = editor->position.y + (float)editor->margin_top;

    mgl_context *context = mgl_get_context();
    mgl_window *window = context->current_window;
    mgl_scissor saved_scissor = {};
    bool scissor_saved = false;
    if(scrollable && window) {
        mgl_window_get_scissor(window, &saved_scissor);
        scissor_saved = true;

        const int inner_width = std::max(0, editor->wrap_width - editor->margin_left - editor->margin_right);
        mgl_scissor child = {};
        child.position.x = (int)editor->position.x + editor->margin_left;
        child.position.y = (int)editor->position.y + editor->margin_top;
        child.size.x = inner_width;
        child.size.y = layout->height();

        const int x1 = std::max(child.position.x, saved_scissor.position.x);
        const int y1 = std::max(child.position.y, saved_scissor.position.y);
        const int x2 = std::min(child.position.x + child.size.x, saved_scissor.position.x + saved_scissor.size.x);
        const int y2 = std::min(child.position.y + child.size.y, saved_scissor.position.y + saved_scissor.size.y);
        mgl_scissor clipped = {};
        clipped.position = mgl_vec2i{x1, y1};
        clipped.size = mgl_vec2i{std::max(0, x2 - x1), std::max(0, y2 - y1)};
        mgl_window_set_scissor(window, &clipped);
    }

    /* Selection background. */
    int sel_lo = 0;
    int sel_hi = 0;
    if(get_ordered_selection(editor, &sel_lo, &sel_hi)) {
        std::vector<mglwin::IntRect> rects;
        layout->selection_rects(sel_lo, sel_hi, rects);
        if(!rects.empty()) {
            context->gl.glDisable(GL_TEXTURE_2D);
            context->gl.glColor4ub(63, 89, 153, (uint8_t)((178 * (int)color.a) / 255));
            context->gl.glBegin(GL_QUADS);
            for(const mglwin::IntRect &rect : rects) {
                const float x0 = origin_x + (float)rect.x;
                const float y0 = origin_y + (float)rect.y;
                const float x1 = x0 + (float)rect.width;
                const float y1 = y0 + (float)rect.height;
                context->gl.glVertex3f(x0, y0, 0.0f);
                context->gl.glVertex3f(x1, y0, 0.0f);
                context->gl.glVertex3f(x1, y1, 0.0f);
                context->gl.glVertex3f(x0, y1, 0.0f);
            }
            context->gl.glEnd();
            context->gl.glEnable(GL_TEXTURE_2D);
        }
    }

    layout->draw(origin_x, origin_y, color);

    if(editor->focused) {
        const double elapsed = mgl_clock_get_elapsed_time_seconds(&editor->caret_timer) - editor->caret_blink_time_seconds;
        const int64_t elapsed_ms = (int64_t)(elapsed * 1000.0);
        if(elapsed_ms % 1000 < 500) {
            int caret_x = 0;
            int caret_y = 0;
            int caret_h = 0;
            if(editor->prefer_prev_line && editor->caret_byte > 0) {
                const int prev = utf8_prev(layout_text(editor), editor->caret_byte);
                layout->cursor_rect(prev, true, &caret_x, &caret_y, &caret_h);
            } else {
                layout->cursor_rect(editor->caret_byte, false, &caret_x, &caret_y, &caret_h);
            }
            if(caret_h <= 0)
                caret_h = layout->line_height();
            const float x0 = origin_x + (float)caret_x;
            const float y0 = origin_y + (float)caret_y;
            const float x1 = x0 + 2.0f;
            const float y1 = y0 + (float)caret_h;

            context->gl.glDisable(GL_TEXTURE_2D);
            context->gl.glColor4ub(229, 229, 255, color.a);
            context->gl.glBegin(GL_QUADS);
                context->gl.glVertex3f(x0, y0, 0.0f);
                context->gl.glVertex3f(x1, y0, 0.0f);
                context->gl.glVertex3f(x1, y1, 0.0f);
                context->gl.glVertex3f(x0, y1, 0.0f);
            context->gl.glEnd();
            context->gl.glEnable(GL_TEXTURE_2D);
        }
    }

    if(scissor_saved)
        mgl_window_set_scissor(window, &saved_scissor);
}

mgl_vec2i mgl_text_edit_get_size(mgl_text_edit *editor, bool use_wrap_width) {
    mgl_text_edit_sync(editor);
    const TextLayout *layout = text_layout(editor);
    if(!layout)
        return mgl_vec2i{0, 0};

    int width = layout->width() + editor->margin_left + editor->margin_right;
    if(use_wrap_width && editor->wrap_width > 0)
        width = editor->wrap_width;
    const int height = layout->height() + editor->margin_top + editor->margin_bottom;
    return mgl_vec2i{width, height};
}

void mgl_text_edit_set_position(mgl_text_edit *editor, mgl_vec2f position) {
    editor->position = position;
}

mgl_vec2f mgl_text_edit_get_position(mgl_text_edit *editor) {
    return editor->position;
}

void mgl_text_edit_set_margins(mgl_text_edit *editor, int left, int top, int right, int bottom) {
    editor->margin_left = left;
    editor->margin_top = top;
    editor->margin_right = right;
    editor->margin_bottom = bottom;
    if(editor->wrap_width > 0 && !editor->single_paragraph_mode)
        refresh_layout_width(editor);
}

bool mgl_text_edit_handle_event(mgl_text_edit *editor, const mgl_event *event) {
    if(!event)
        return false;

    switch(event->type) {
        case MGL_EVENT_TEXT_ENTERED: {
            if(!editor->focused)
                break;
            if(event->text.codepoint >= 32 && event->text.codepoint != 127) {
                if(editor->number_mode) {
                    const uint32_t cp = event->text.codepoint;
                    const bool is_digit = cp >= '0' && cp <= '9';
                    const bool is_minus = cp == '-';
                    const bool is_decimal_point = cp == '.';
                    if(!is_digit && !is_minus && !is_decimal_point)
                        break;
                    if(is_decimal_point) {
                        if(editor->num_max_decimals <= 0)
                            break;
                        int sel_lo = 0;
                        int sel_hi = 0;
                        const bool has_selection = get_ordered_selection(editor, &sel_lo, &sel_hi);
                        const std::string &text = layout_text(editor);
                        const size_t decimal_point = text.find('.');
                        if(decimal_point != std::string::npos &&
                           !(has_selection && (int)decimal_point >= sel_lo && (int)decimal_point < sel_hi))
                            break;
                    }
                    if(is_minus) {
                        if(editor->num_min >= 0)
                            break;
                        int sel_lo = 0;
                        int sel_hi = 0;
                        const bool has_selection = get_ordered_selection(editor, &sel_lo, &sel_hi);
                        const int insert_pos = has_selection ? sel_lo : editor->caret_byte;
                        const std::string &text = layout_text(editor);
                        const bool existing_minus = !text.empty() && text[0] == '-';
                        const bool selection_covers_start = has_selection && insert_pos == 0;
                        if(insert_pos != 0 || (existing_minus && !selection_covers_start))
                            break;
                    }
                }
                editor->caret_blink_time_seconds = mgl_clock_get_elapsed_time_seconds(&editor->caret_timer);
                mgl_text_edit_insert(editor, event->text.str, -1);
            }
            return true;
        }

        case MGL_EVENT_KEY_PRESSED: {
            if(!editor->focused)
                break;
            editor->caret_blink_time_seconds = mgl_clock_get_elapsed_time_seconds(&editor->caret_timer);

            switch(event->key.code) {
                case MGL_KEY_UP: {
                    mgl_text_edit_move_vertical(editor, -1, event->key.key_states.shift);
                    break;
                }
                case MGL_KEY_DOWN: {
                    mgl_text_edit_move_vertical(editor, 1, event->key.key_states.shift);
                    break;
                }
                case MGL_KEY_LEFT: {
                    if(event->key.key_states.control)
                        mgl_text_edit_move_word_left(editor, event->key.key_states.shift);
                    else
                        mgl_text_edit_move_left(editor, event->key.key_states.shift);
                    break;
                }
                case MGL_KEY_RIGHT: {
                    if(event->key.key_states.control)
                        mgl_text_edit_move_word_right(editor, event->key.key_states.shift);
                    else
                        mgl_text_edit_move_right(editor, event->key.key_states.shift);
                    break;
                }
                case MGL_KEY_HOME: {
                    mgl_text_edit_move_home(editor, event->key.key_states.shift);
                    break;
                }
                case MGL_KEY_END: {
                    mgl_text_edit_move_end(editor, event->key.key_states.shift);
                    break;
                }
                case MGL_KEY_BACKSPACE: {
                    if(event->key.key_states.control)
                        mgl_text_edit_delete_word(editor, -1);
                    else
                        mgl_text_edit_delete(editor, -1, 1);
                    break;
                }
                case MGL_KEY_DELETE: {
                    if(event->key.key_states.control)
                        mgl_text_edit_delete_word(editor, 1);
                    else
                        mgl_text_edit_delete(editor, 1, 1);
                    break;
                }
                case MGL_KEY_ENTER:
                case MGL_KEY_NUMPAD_ENTER: {
                    mgl_text_edit_insert(editor, "\n", 1);
                    break;
                }
                case MGL_KEY_A: {
                    if(event->key.key_states.control) {
                        editor->sel_byte = 0;
                        editor->caret_byte = layout_len(editor);
                        editor->prefer_prev_line = false;
                        editor->goal_x_pu = -1;
                    }
                    break;
                }
                case MGL_KEY_C: {
                    if(event->key.key_states.control) {
                        int lo = 0;
                        int hi = 0;
                        if(get_ordered_selection(editor, &lo, &hi)) {
                            const int real_lo = layout_to_real_byte(editor, lo);
                            const int real_hi = layout_to_real_byte(editor, hi);
                            const std::string &buffer = real_buffer(editor);
                            if(real_hi > real_lo && mgl_get_context()->current_window)
                                mgl_window_set_clipboard(mgl_get_context()->current_window,
                                    buffer.data() + real_lo, (size_t)(real_hi - real_lo));
                        }
                    }
                    break;
                }
                case MGL_KEY_X: {
                    if(event->key.key_states.control) {
                        int lo = 0;
                        int hi = 0;
                        if(get_ordered_selection(editor, &lo, &hi)) {
                            const int real_lo = layout_to_real_byte(editor, lo);
                            const int real_hi = layout_to_real_byte(editor, hi);
                            const std::string &buffer = real_buffer(editor);
                            if(real_hi > real_lo && mgl_get_context()->current_window) {
                                mgl_window_set_clipboard(mgl_get_context()->current_window,
                                    buffer.data() + real_lo, (size_t)(real_hi - real_lo));
                                mgl_text_edit_delete(editor, 1, 1);
                            }
                        }
                    }
                    break;
                }
                case MGL_KEY_V: {
                    if(event->key.key_states.control) {
                        char *clipboard_text = nullptr;
                        size_t clipboard_text_size = 0;
                        mgl_window *window = mgl_get_context()->current_window;
                        if(window && mgl_window_get_clipboard_string(window, &clipboard_text, &clipboard_text_size)) {
                            if(editor->number_mode) {
                                char filtered[32] = {};
                                const int out = filter_number_chars(clipboard_text, clipboard_text_size,
                                    editor->num_min < 0, editor->num_max_decimals > 0, filtered, sizeof(filtered));
                                mgl_text_edit_insert(editor, filtered, out);
                            } else {
                                mgl_text_edit_insert(editor, clipboard_text, (int)clipboard_text_size);
                            }
                            free(clipboard_text);
                        }
                    }
                    break;
                }
                default:
                    break;
            }
            return true;
        }

        case MGL_EVENT_MOUSE_BUTTON_PRESSED: {
            if(event->mouse_button.button == MGL_BUTTON_LEFT) {
                const int rel_x = event->mouse_button.x - (int)editor->position.x;
                const int rel_y = event->mouse_button.y - (int)editor->position.y;
                const mgl_vec2i size = mgl_text_edit_get_size(editor, true);
                if(rel_x >= 0 && rel_y >= 0 && rel_x <= size.x && rel_y <= size.y) {
                    mgl_text_edit_set_focused(editor, true);
                    if(event->mouse_button.key_states.shift) {
                        mgl_text_edit_set_caret_from_mouse(editor, rel_x, rel_y, true);
                    } else {
                        mgl_text_edit_set_caret_from_mouse(editor, rel_x, rel_y, false);
                        editor->sel_byte = editor->caret_byte;
                    }
                    editor->mouse_dragging = true;
                    return true;
                } else {
                    mgl_text_edit_set_focused(editor, false);
                }
            }
            break;
        }

        case MGL_EVENT_MOUSE_BUTTON_RELEASED: {
            if(event->mouse_button.button == MGL_BUTTON_LEFT) {
                editor->mouse_dragging = false;
                if(editor->sel_byte == editor->caret_byte) {
                    editor->sel_byte = -1;
                    return true;
                }
            }
            break;
        }

        case MGL_EVENT_MOUSE_MOVED: {
            if(editor->mouse_dragging) {
                const int rel_x = event->mouse_move.x - (int)editor->position.x;
                const int rel_y = event->mouse_move.y - (int)editor->position.y;
                mgl_text_edit_set_caret_from_mouse(editor, rel_x, rel_y, true);
                editor->caret_blink_time_seconds = mgl_clock_get_elapsed_time_seconds(&editor->caret_timer);
                return true;
            }
            break;
        }

        default:
            break;
    }
    return false;
}

}
