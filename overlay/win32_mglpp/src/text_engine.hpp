#ifndef MGLWIN_TEXT_ENGINE_HPP
#define MGLWIN_TEXT_ENGINE_HPP

#include <mgl/graphics/color.h>
#include <mgl/system/vec.h>

#include "win32_utils.hpp"
#include <dwrite.h>

#include <stdint.h>
#include <string>
#include <vector>

namespace mglwin {

struct TextLineInfo {
    int byte_start = 0;
    int byte_content_end = 0;   /* excludes newline characters */
    int byte_visible_end = 0;   /* excludes trailing whitespace and newline */
    int byte_raw_end = 0;       /* includes newline characters */
    int u16_start = 0;
    int u16_end = 0;
    float top = 0.0f;
    float height = 0.0f;
    float baseline = 0.0f;
    bool trimmed = false;
};

struct IntRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

class TextLayout {
public:
    TextLayout();
    ~TextLayout();
    TextLayout(const TextLayout &other);
    TextLayout &operator=(const TextLayout &other);

    bool set_font(const char *font_desc);
    void set_text(const std::string &utf8);
    void set_wrap_width(int width);
    void set_max_rows(int rows);
    void set_single_paragraph_mode(bool enabled);

    const std::string &text() const { return text_; }
    int byte_length() const { return static_cast<int>(text_.size()); }
    int width() const;
    int height() const;
    int line_height() const;
    int font_size_px() const { return font_size_px_; }
    const std::string &font_description() const { return font_desc_; }

    int line_count() const;
    int line_start_byte(int line) const;
    int line_end_byte(int line) const;
    int line_visible_end_byte(int line) const;
    int line_index_for_byte(int byte, bool prefer_previous_line) const;
    float line_top(int line) const;
    float line_height_at(int line) const;

    int byte_to_codepoint(int byte) const;
    int codepoint_to_byte(int codepoint) const;

    bool index_to_line_x(int byte, bool trailing, int *line, int *x) const;
    bool xy_to_index(int x, int y, int *byte, int *trailing) const;
    bool cursor_rect(int byte, bool trailing, int *x, int *y, int *height) const;
    void selection_rects(int byte_lo, int byte_hi, std::vector<IntRect> &out) const;

    void draw(float x, float y, mgl_color color);

    static int parse_font_size_px(const char *font_desc);
    static bool default_font_name(char *buffer, size_t buffer_size);

private:
    void release_layout();
    void rebuild();
    void ensure_texture();
    void release_texture();
    void release_bitmap_target();

    std::string text_;
    std::string sanitized_text_;
    std::string font_desc_;
    std::wstring wide_text_;

    std::wstring family_;
    DWRITE_FONT_WEIGHT weight_ = DWRITE_FONT_WEIGHT_NORMAL;
    DWRITE_FONT_STYLE style_ = DWRITE_FONT_STYLE_NORMAL;
    DWRITE_FONT_STRETCH stretch_ = DWRITE_FONT_STRETCH_NORMAL;
    float font_size_px_ = 16.0f;

    int wrap_width_ = 0;
    int max_rows_ = 0;
    bool single_paragraph_ = false;
    bool layout_dirty_ = true;
    bool texture_dirty_ = true;

    IDWriteTextFormat *format_ = nullptr;
    IDWriteTextLayout *layout_ = nullptr;

    std::vector<TextLineInfo> lines_;
    std::vector<int> byte_to_u16_;
    std::vector<int> u16_to_byte_;
    std::vector<int> byte_to_cp_;
    std::vector<int> cp_to_byte_;
    int utf16_length_ = 0;
    int codepoint_count_ = 0;

    int measured_width_ = 0;
    int measured_height_ = 0;
    int line_height_ = 0;

    IDWriteBitmapRenderTarget *bitmap_target_ = nullptr;
    int bitmap_width_ = 0;
    int bitmap_height_ = 0;
    unsigned int texture_ = 0;
    int texture_width_ = 0;
    int texture_height_ = 0;
};

} // namespace mglwin

#endif // MGLWIN_TEXT_ENGINE_HPP
