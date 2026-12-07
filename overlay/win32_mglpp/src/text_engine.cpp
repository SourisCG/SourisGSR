#include "text_engine.hpp"

#include "win32_utils.hpp"
#include "win32_internal.hpp"

#include <mgl/mgl.h>
#include <mgl/graphics/texture.h>
#include <mgl/system/utf8.h>

#include <windows.h>
#include <dwrite.h>
#include <objbase.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

IDWriteFactory *dwrite_factory = nullptr;
IDWriteGdiInterop *dwrite_gdi_interop = nullptr;
IDWriteRenderingParams *dwrite_rendering_params = nullptr;

template <typename T>
void release_com(T *&ptr) {
    if(ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

bool ensure_dwrite() {
    if(dwrite_factory)
        return true;

    /* DWrite does not strictly require COM, but GDI interop is happier with it.
       Ignore RPC_E_CHANGED_MODE when the host already initialized a different
       apartment model. */
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    HRESULT hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown **>(&dwrite_factory));
    if(FAILED(hr) || !dwrite_factory) {
        fprintf(stderr, "mgl error: DWriteCreateFactory failed (0x%08lx)\n", (unsigned long)hr);
        dwrite_factory = nullptr;
        return false;
    }

    hr = dwrite_factory->GetGdiInterop(&dwrite_gdi_interop);
    if(FAILED(hr))
        dwrite_gdi_interop = nullptr;

    hr = dwrite_factory->CreateCustomRenderingParams(1.8f, 0.5f, 0.0f,
        DWRITE_PIXEL_GEOMETRY_FLAT, DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC,
        &dwrite_rendering_params);
    if(FAILED(hr)) {
        dwrite_rendering_params = nullptr;
        dwrite_factory->CreateRenderingParams(&dwrite_rendering_params);
    }

    return true;
}

class BitmapTextRenderer final : public IDWriteTextRenderer {
public:
    BitmapTextRenderer(IDWriteBitmapRenderTarget *target, IDWriteRenderingParams *params, COLORREF color)
        : target_(target), params_(params), color_(color) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppvObject) override {
        if(!ppvObject) return E_POINTER;
        if(riid == __uuidof(IUnknown) || riid == __uuidof(IDWritePixelSnapping) || riid == __uuidof(IDWriteTextRenderer)) {
            *ppvObject = static_cast<IDWriteTextRenderer*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }

    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void *, BOOL *isDisabled) override {
        if(isDisabled) *isDisabled = FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void *, DWRITE_MATRIX *transform) override {
        if(!target_) return E_FAIL;
        return target_->GetCurrentTransform(transform);
    }
    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void *, FLOAT *pixelsPerDip) override {
        if(pixelsPerDip) *pixelsPerDip = target_ ? target_->GetPixelsPerDip() : 1.0f;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawGlyphRun(void *, FLOAT baselineOriginX, FLOAT baselineOriginY,
            DWRITE_MEASURING_MODE measuringMode, DWRITE_GLYPH_RUN const *glyphRun,
            DWRITE_GLYPH_RUN_DESCRIPTION const *, IUnknown *) override {
        if(!target_) return E_FAIL;
        return target_->DrawGlyphRun(baselineOriginX, baselineOriginY, measuringMode, glyphRun, params_, color_, nullptr);
    }
    HRESULT STDMETHODCALLTYPE DrawUnderline(void *, FLOAT, FLOAT, DWRITE_UNDERLINE const *, IUnknown *) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawStrikethrough(void *, FLOAT, FLOAT, DWRITE_STRIKETHROUGH const *, IUnknown *) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawInlineObject(void *, FLOAT, FLOAT, IDWriteInlineObject *, BOOL, BOOL, IUnknown *) override { return S_OK; }

private:
    IDWriteBitmapRenderTarget *target_;
    IDWriteRenderingParams *params_;
    COLORREF color_;
};

std::string lower_ascii(std::string value) {
    for(char &c : value) {
        if(c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
    }
    return value;
}

bool equals_ascii_case_insensitive(const std::string &a, const char *b) {
    return lower_ascii(a) == lower_ascii(b ? b : "");
}

std::vector<std::string> split_whitespace(const std::string &str) {
    std::vector<std::string> result;
    size_t i = 0;
    while(i < str.size()) {
        while(i < str.size() && std::isspace((unsigned char)str[i]))
            ++i;
        const size_t start = i;
        while(i < str.size() && !std::isspace((unsigned char)str[i]))
            ++i;
        if(i > start)
            result.push_back(str.substr(start, i - start));
    }
    return result;
}

std::string default_font_name_string() {
    NONCLIENTMETRICSW metrics = {};
    metrics.cbSize = sizeof(metrics);
    if(SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0)) {
        const std::string name = mglwin::wide_to_utf8(metrics.lfMessageFont.lfFaceName);
        if(!name.empty())
            return name;
    }
    return "Segoe UI";
}

struct ParsedFont {
    std::wstring family;
    DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
    DWRITE_FONT_STYLE style = DWRITE_FONT_STYLE_NORMAL;
    DWRITE_FONT_STRETCH stretch = DWRITE_FONT_STRETCH_NORMAL;
    float size_px = 16.0f;
};

bool parse_number_token(const std::string &token, float &out_value, bool &out_is_pixels) {
    if(token.empty())
        return false;

    std::string number = token;
    out_is_pixels = false;
    if(number.size() > 2) {
        const std::string suffix = lower_ascii(number.substr(number.size() - 2));
        if(suffix == "px") {
            out_is_pixels = true;
            number = number.substr(0, number.size() - 2);
        } else if(suffix == "pt") {
            out_is_pixels = false;
            number = number.substr(0, number.size() - 2);
        }
    }

    if(number.empty())
        return false;

    char *end = nullptr;
    const double value = strtod(number.c_str(), &end);
    if(!end || *end != '\0' || end == number.c_str())
        return false;

    out_value = (float)value;
    return true;
}

ParsedFont parse_font(const char *font_desc) {
    ParsedFont parsed;
    std::vector<std::string> tokens = split_whitespace(font_desc ? font_desc : "");

    float size = 10.0f;
    bool size_is_pixels = false;
    bool size_found = false;

    for(size_t i = 0; i < tokens.size();) {
        const std::string lower = lower_ascii(tokens[i]);
        float value = 0.0f;
        bool is_pixels = false;
        if(!size_found && parse_number_token(lower, value, is_pixels)) {
            size = value;
            size_is_pixels = is_pixels;
            size_found = true;
            tokens.erase(tokens.begin() + (std::ptrdiff_t)i);
            continue;
        }

        bool remove = true;
        if(lower == "bold" || lower == "strong") {
            parsed.weight = DWRITE_FONT_WEIGHT_BOLD;
        } else if(lower == "semi-bold" || lower == "semibold" || lower == "demibold" || lower == "demi-bold") {
            parsed.weight = DWRITE_FONT_WEIGHT_SEMI_BOLD;
        } else if(lower == "light") {
            parsed.weight = DWRITE_FONT_WEIGHT_LIGHT;
        } else if(lower == "ultra-light" || lower == "ultralight" || lower == "extra-light" || lower == "extralight") {
            parsed.weight = DWRITE_FONT_WEIGHT_EXTRA_LIGHT;
        } else if(lower == "thin" || lower == "hairline") {
            parsed.weight = DWRITE_FONT_WEIGHT_THIN;
        } else if(lower == "medium") {
            parsed.weight = DWRITE_FONT_WEIGHT_MEDIUM;
        } else if(lower == "black" || lower == "heavy") {
            parsed.weight = DWRITE_FONT_WEIGHT_BLACK;
        } else if(lower == "extra-bold" || lower == "extrabold" || lower == "ultra-bold" || lower == "ultrabold") {
            parsed.weight = DWRITE_FONT_WEIGHT_EXTRA_BOLD;
        } else if(lower == "normal" || lower == "regular" || lower == "book") {
            parsed.weight = DWRITE_FONT_WEIGHT_NORMAL;
        } else if(lower == "italic") {
            parsed.style = DWRITE_FONT_STYLE_ITALIC;
        } else if(lower == "oblique") {
            parsed.style = DWRITE_FONT_STYLE_OBLIQUE;
        } else if(lower == "condensed" || lower == "narrow") {
            parsed.stretch = DWRITE_FONT_STRETCH_CONDENSED;
        } else if(lower == "semi-condensed" || lower == "semicondensed") {
            parsed.stretch = DWRITE_FONT_STRETCH_SEMI_CONDENSED;
        } else if(lower == "expanded" || lower == "wide") {
            parsed.stretch = DWRITE_FONT_STRETCH_EXPANDED;
        } else if(lower == "semi-expanded" || lower == "semiexpanded") {
            parsed.stretch = DWRITE_FONT_STRETCH_SEMI_EXPANDED;
        } else if(lower == "ultra-condensed" || lower == "ultracondensed") {
            parsed.stretch = DWRITE_FONT_STRETCH_ULTRA_CONDENSED;
        } else if(lower == "extra-condensed" || lower == "extracondensed") {
            parsed.stretch = DWRITE_FONT_STRETCH_EXTRA_CONDENSED;
        } else if(lower == "ultra-expanded" || lower == "ultraexpanded") {
            parsed.stretch = DWRITE_FONT_STRETCH_ULTRA_EXPANDED;
        } else if(lower == "extra-expanded" || lower == "extraexpanded") {
            parsed.stretch = DWRITE_FONT_STRETCH_EXTRA_EXPANDED;
        } else {
            remove = false;
        }

        if(remove)
            tokens.erase(tokens.begin() + (std::ptrdiff_t)i);
        else
            ++i;
    }

    std::string family;
    for(const std::string &token : tokens) {
        if(!family.empty())
            family += ' ';
        family += token;
    }

    const std::string family_lower = lower_ascii(family);
    if(family.empty() || family_lower == "sans" || family_lower == "sans-serif" ||
       family_lower == "sansserif" || family_lower == "sans serif" ||
       family_lower == "system" || family_lower == "ui") {
        family = default_font_name_string();
    } else if(family_lower == "serif") {
        family = "Times New Roman";
    } else if(family_lower == "monospace" || family_lower == "mono") {
        family = "Consolas";
    }

    parsed.family = mglwin::utf8_to_wide(family);
    if(parsed.family.empty())
        parsed.family = mglwin::utf8_to_wide(default_font_name_string());

    if(size <= 0.0f)
        size = 10.0f;
    parsed.size_px = size_is_pixels ? size : size * (96.0f / 72.0f);
    if(parsed.size_px < 1.0f)
        parsed.size_px = 1.0f;

    return parsed;
}

} // namespace

namespace mglwin {

void text_engine_shutdown() {
    release_com(dwrite_rendering_params);
    release_com(dwrite_gdi_interop);
    release_com(dwrite_factory);
}

TextLayout::TextLayout() {
}

TextLayout::~TextLayout() {
    release_texture();
    release_bitmap_target();
    release_layout();
}

TextLayout::TextLayout(const TextLayout &other) {
    font_desc_ = other.font_desc_;
    text_ = other.text_;
    family_ = other.family_;
    weight_ = other.weight_;
    style_ = other.style_;
    stretch_ = other.stretch_;
    font_size_px_ = other.font_size_px_;
    wrap_width_ = other.wrap_width_;
    max_rows_ = other.max_rows_;
    single_paragraph_ = other.single_paragraph_;
    rebuild();
}

TextLayout &TextLayout::operator=(const TextLayout &other) {
    if(this == &other)
        return *this;

    release_texture();
    release_bitmap_target();
    release_layout();

    font_desc_ = other.font_desc_;
    text_ = other.text_;
    family_ = other.family_;
    weight_ = other.weight_;
    style_ = other.style_;
    stretch_ = other.stretch_;
    font_size_px_ = other.font_size_px_;
    wrap_width_ = other.wrap_width_;
    max_rows_ = other.max_rows_;
    single_paragraph_ = other.single_paragraph_;
    rebuild();
    return *this;
}

bool TextLayout::set_font(const char *font_desc) {
    font_desc_ = font_desc ? font_desc : "";
    const ParsedFont parsed = parse_font(font_desc);
    family_ = parsed.family;
    weight_ = parsed.weight;
    style_ = parsed.style;
    stretch_ = parsed.stretch;
    font_size_px_ = parsed.size_px;
    rebuild();
    return true;
}

void TextLayout::set_text(const std::string &utf8) {
    if(text_ == utf8)
        return;
    text_ = utf8;
    rebuild();
}

void TextLayout::set_wrap_width(int width) {
    width = std::max(0, width);
    if(wrap_width_ == width)
        return;
    wrap_width_ = width;
    rebuild();
}

void TextLayout::set_max_rows(int rows) {
    rows = std::max(0, rows);
    if(max_rows_ == rows)
        return;
    max_rows_ = rows;
    rebuild();
}

void TextLayout::set_single_paragraph_mode(bool enabled) {
    if(single_paragraph_ == enabled)
        return;
    single_paragraph_ = enabled;
    rebuild();
}

void TextLayout::release_layout() {
    release_com(layout_);
    release_com(format_);
    lines_.clear();
    byte_to_u16_.clear();
    u16_to_byte_.clear();
    byte_to_cp_.clear();
    cp_to_byte_.clear();
    utf16_length_ = 0;
    codepoint_count_ = 0;
}

void TextLayout::rebuild() {
    release_layout();
    texture_dirty_ = true;
    measured_width_ = 0;
    measured_height_ = 0;
    line_height_ = std::max(1, (int)std::lround(font_size_px_ * 1.35f));

    if(!ensure_dwrite())
        return;

    /* Build sanitized UTF-8 + UTF-16 and caret mappings. Invalid bytes are
       replaced one-for-one with '?' so public byte offsets stay stable. */
    sanitized_text_.clear();
    wide_text_.clear();
    sanitized_text_.reserve(text_.size());
    wide_text_.reserve(text_.size());

    byte_to_u16_.assign(text_.size() + 1, 0);
    byte_to_cp_.assign(text_.size() + 1, 0);
    cp_to_byte_.clear();
    cp_to_byte_.reserve(text_.size() + 1);

    size_t i = 0;
    while(i < text_.size()) {
        uint32_t codepoint = 0;
        size_t length = 1;
        const bool valid = mgl_utf8_decode((const unsigned char *)text_.data() + i,
            text_.size() - i, &codepoint, &length);

        if(valid) {
            sanitized_text_.append(text_, i, length);
        } else {
            codepoint = '?';
            length = 1;
            sanitized_text_.push_back('?');
        }

        const int byte_start = (int)i;
        const int u16_start = (int)wide_text_.size();
        const int codepoint_index = (int)cp_to_byte_.size();

        if(codepoint <= 0xFFFF) {
            if(codepoint >= 0xD800 && codepoint <= 0xDFFF)
                wide_text_.push_back((wchar_t)'?');
            else
                wide_text_.push_back((wchar_t)codepoint);
        } else if(codepoint <= 0x10FFFF) {
            const uint32_t value = codepoint - 0x10000;
            wide_text_.push_back((wchar_t)(0xD800 + (value >> 10)));
            wide_text_.push_back((wchar_t)(0xDC00 + (value & 0x3FF)));
        } else {
            wide_text_.push_back((wchar_t)'?');
        }

        for(size_t k = 0; k < length; ++k) {
            byte_to_u16_[i + k] = u16_start;
            byte_to_cp_[i + k] = codepoint_index;
        }

        cp_to_byte_.push_back(byte_start);
        i += length;
    }

    byte_to_u16_[text_.size()] = (int)wide_text_.size();
    byte_to_cp_[text_.size()] = (int)cp_to_byte_.size();
    cp_to_byte_.push_back((int)text_.size());

    utf16_length_ = (int)wide_text_.size();
    codepoint_count_ = (int)cp_to_byte_.size() - 1;

    u16_to_byte_.assign((size_t)utf16_length_ + 1, 0);
    for(int cp = 0; cp < codepoint_count_; ++cp) {
        const int byte_start = cp_to_byte_[(size_t)cp];
        const int u16_start = byte_to_u16_[(size_t)byte_start];
        const int u16_end = (cp + 1 < codepoint_count_) ? byte_to_u16_[(size_t)cp_to_byte_[(size_t)cp + 1]] : utf16_length_;
        for(int u = u16_start; u < u16_end; ++u)
            u16_to_byte_[(size_t)u] = byte_start;
    }
    u16_to_byte_[(size_t)utf16_length_] = (int)text_.size();

    HRESULT hr = dwrite_factory->CreateTextFormat(family_.c_str(), nullptr,
        weight_, style_, stretch_, font_size_px_, L"en-us", &format_);
    if(FAILED(hr) || !format_) {
        const std::wstring fallback_family = mglwin::utf8_to_wide(default_font_name_string());
        release_com(format_);
        hr = dwrite_factory->CreateTextFormat(fallback_family.c_str(), nullptr,
            weight_, style_, stretch_, font_size_px_, L"en-us", &format_);
    }
    if(FAILED(hr) || !format_) {
        release_com(format_);
        hr = dwrite_factory->CreateTextFormat(L"Segoe UI", nullptr,
            weight_, style_, stretch_, font_size_px_, L"en-us", &format_);
    }
    if(FAILED(hr) || !format_)
        return;

    format_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    format_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);

    const int effective_wrap = single_paragraph_ ? 0 : wrap_width_;
    format_->SetWordWrapping(effective_wrap > 0 ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    format_->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_DEFAULT, 0.0f, 0.0f);

    if(text_.empty()) {
        IDWriteTextLayout *probe = nullptr;
        if(SUCCEEDED(dwrite_factory->CreateTextLayout(L"Ag", 2, format_, 1.0e6f, 1.0e6f, &probe)) && probe) {
            DWRITE_TEXT_METRICS probe_metrics = {};
            if(SUCCEEDED(probe->GetMetrics(&probe_metrics)) && probe_metrics.height > 0.0f)
                line_height_ = std::max(1, (int)std::ceil(probe_metrics.height));
            probe->Release();
        }
        measured_width_ = 0;
        measured_height_ = line_height_;

        TextLineInfo info = {};
        info.height = (float)line_height_;
        lines_.push_back(info);
        return;
    }

    const float max_width = effective_wrap > 0 ? (float)effective_wrap : 1.0e6f;
    hr = dwrite_factory->CreateTextLayout(wide_text_.c_str(), (UINT32)wide_text_.size(),
        format_, max_width, 1.0e6f, &layout_);
    if(FAILED(hr) || !layout_) {
        release_com(layout_);
        return;
    }

    if(max_rows_ > 0) {
        UINT32 line_count = 0;
        layout_->GetLineMetrics(nullptr, 0, &line_count);
        if(line_count > 0) {
            std::vector<DWRITE_LINE_METRICS> temp(line_count);
            layout_->GetLineMetrics(temp.data(), line_count, &line_count);
            const float single_line_height = line_count > 0 ? temp[0].height : font_size_px_ * 1.35f;
            layout_->SetMaxHeight(single_line_height * (float)max_rows_ + 0.5f);

            IDWriteInlineObject *ellipsis = nullptr;
            dwrite_factory->CreateEllipsisTrimmingSign(format_, &ellipsis);
            DWRITE_TRIMMING trimming = {};
            trimming.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
            trimming.delimiter = 0;
            trimming.delimiterCount = 0;
            layout_->SetTrimming(&trimming, ellipsis);
            if(ellipsis)
                ellipsis->Release();
        }
    }

    DWRITE_TEXT_METRICS metrics = {};
    hr = layout_->GetMetrics(&metrics);
    if(FAILED(hr))
        return;

    measured_width_ = (int)std::ceil(std::max(metrics.width, metrics.widthIncludingTrailingWhitespace));
    measured_height_ = (int)std::ceil(metrics.height);
    if(measured_width_ < 0)
        measured_width_ = 0;

    UINT32 line_count = 0;
    layout_->GetLineMetrics(nullptr, 0, &line_count);
    if(line_count > 0) {
        std::vector<DWRITE_LINE_METRICS> line_metrics(line_count);
        layout_->GetLineMetrics(line_metrics.data(), line_count, &line_count);

        int u16_pos = 0;
        float top = 0.0f;
        for(UINT32 line_index = 0; line_index < line_count; ++line_index) {
            const DWRITE_LINE_METRICS &source = line_metrics[line_index];
            TextLineInfo info = {};
            info.u16_start = u16_pos;
            info.u16_end = std::min(u16_pos + (int)source.length, utf16_length_);
            const int u16_content_end = std::max(info.u16_start, info.u16_end - (int)source.newlineLength);
            const int u16_visible_end = std::max(info.u16_start, u16_content_end - (int)source.trailingWhitespaceLength);

            info.byte_start = u16_to_byte_[(size_t)std::clamp(info.u16_start, 0, utf16_length_)];
            info.byte_raw_end = u16_to_byte_[(size_t)std::clamp(info.u16_end, 0, utf16_length_)];
            info.byte_content_end = u16_to_byte_[(size_t)std::clamp(u16_content_end, 0, utf16_length_)];
            info.byte_visible_end = u16_to_byte_[(size_t)std::clamp(u16_visible_end, 0, utf16_length_)];

            info.byte_start = std::clamp(info.byte_start, 0, (int)text_.size());
            info.byte_raw_end = std::clamp(info.byte_raw_end, info.byte_start, (int)text_.size());
            info.byte_content_end = std::clamp(info.byte_content_end, info.byte_start, info.byte_raw_end);
            info.byte_visible_end = std::clamp(info.byte_visible_end, info.byte_start, info.byte_content_end);

            info.top = top;
            info.height = source.height;
            info.baseline = source.baseline;
            info.trimmed = source.isTrimmed != FALSE;
            lines_.push_back(info);

            top += source.height;
            u16_pos = info.u16_end;
        }

        if(!lines_.empty()) {
            line_height_ = std::max(1, (int)std::lround(lines_[0].height));
            measured_height_ = std::max(measured_height_, (int)std::ceil(top));
        }
    } else {
        TextLineInfo info = {};
        info.byte_start = 0;
        info.byte_content_end = (int)text_.size();
        info.byte_visible_end = (int)text_.size();
        info.byte_raw_end = (int)text_.size();
        info.u16_start = 0;
        info.u16_end = utf16_length_;
        info.height = font_size_px_ * 1.35f;
        lines_.push_back(info);
        line_height_ = std::max(1, (int)std::lround(info.height));
    }

    if(text_.empty()) {
        measured_width_ = 0;
        measured_height_ = line_height_;
    }

    if(measured_height_ <= 0)
        measured_height_ = line_height_;
}

int TextLayout::width() const {
    return measured_width_;
}

int TextLayout::height() const {
    return measured_height_;
}

int TextLayout::line_height() const {
    return line_height_;
}

int TextLayout::line_count() const {
    return (int)lines_.size();
}

int TextLayout::line_start_byte(int line) const {
    if(lines_.empty())
        return 0;
    line = std::clamp(line, 0, (int)lines_.size() - 1);
    return lines_[(size_t)line].byte_start;
}

int TextLayout::line_end_byte(int line) const {
    if(lines_.empty())
        return (int)text_.size();
    line = std::clamp(line, 0, (int)lines_.size() - 1);
    return lines_[(size_t)line].byte_visible_end;
}

int TextLayout::line_visible_end_byte(int line) const {
    return line_end_byte(line);
}

int TextLayout::line_index_for_byte(int byte, bool prefer_previous_line) const {
    if(lines_.empty())
        return 0;

    int position = std::clamp(byte, 0, (int)text_.size());
    if(prefer_previous_line && position > 0) {
        const size_t prev = mgl_utf8_get_start_of_codepoint(
            (const unsigned char *)text_.data(), text_.size(), (size_t)position - 1);
        position = (int)prev;
    }

    for(size_t i = 0; i < lines_.size(); ++i) {
        if(position < lines_[i].byte_raw_end)
            return (int)i;
    }
    return (int)lines_.size() - 1;
}

float TextLayout::line_top(int line) const {
    if(lines_.empty())
        return 0.0f;
    line = std::clamp(line, 0, (int)lines_.size() - 1);
    return lines_[(size_t)line].top;
}

float TextLayout::line_height_at(int line) const {
    if(lines_.empty())
        return (float)line_height_;
    line = std::clamp(line, 0, (int)lines_.size() - 1);
    return lines_[(size_t)line].height;
}

int TextLayout::byte_to_codepoint(int byte) const {
    byte = std::clamp(byte, 0, (int)text_.size());
    if(byte_to_cp_.empty())
        return 0;
    return byte_to_cp_[(size_t)byte];
}

int TextLayout::codepoint_to_byte(int codepoint) const {
    if(cp_to_byte_.empty())
        return 0;
    codepoint = std::clamp(codepoint, 0, (int)cp_to_byte_.size() - 1);
    return cp_to_byte_[(size_t)codepoint];
}

bool TextLayout::index_to_line_x(int byte, bool trailing, int *line, int *x) const {
    if(line)
        *line = 0;
    if(x)
        *x = 0;
    if(!layout_ || lines_.empty())
        return false;

    byte = std::clamp(byte, 0, (int)text_.size());
    const int u16 = byte_to_u16_.empty() ? 0 : byte_to_u16_[(size_t)byte];

    FLOAT point_x = 0.0f;
    FLOAT point_y = 0.0f;
    DWRITE_HIT_TEST_METRICS metrics = {};
    if(FAILED(layout_->HitTestTextPosition((UINT32)std::clamp(u16, 0, utf16_length_), trailing ? TRUE : FALSE,
        &point_x, &point_y, &metrics))) {
        return false;
    }

    int resolved_line = (int)lines_.size() - 1;
    const float hit_top = metrics.height > 0.0f ? metrics.top : point_y;
    for(size_t i = 0; i < lines_.size(); ++i) {
        if(hit_top < lines_[i].top + lines_[i].height + 0.5f) {
            resolved_line = (int)i;
            break;
        }
    }

    if(line)
        *line = resolved_line;
    if(x)
        *x = (int)std::lround(point_x);
    return true;
}

bool TextLayout::xy_to_index(int x, int y, int *byte, int *trailing) const {
    if(byte)
        *byte = 0;
    if(trailing)
        *trailing = 0;
    if(!layout_ || lines_.empty())
        return false;

    const float max_x = (float)std::max(0, measured_width_);
    const float max_y = (float)std::max(0, measured_height_ - 1);
    const FLOAT point_x = (FLOAT)std::clamp(x, 0, (int)max_x);
    const FLOAT point_y = (FLOAT)std::clamp(y, 0, (int)max_y);

    BOOL is_trailing = FALSE;
    BOOL is_inside = FALSE;
    DWRITE_HIT_TEST_METRICS metrics = {};
    if(FAILED(layout_->HitTestPoint(point_x, point_y, &is_trailing, &is_inside, &metrics)))
        return false;

    int u16 = (int)metrics.textPosition;
    if(is_trailing)
        u16 += (int)metrics.length;
    u16 = std::clamp(u16, 0, utf16_length_);

    if(byte)
        *byte = u16_to_byte_[(size_t)u16];
    if(trailing)
        *trailing = is_trailing ? 1 : 0;
    return true;
}

bool TextLayout::cursor_rect(int byte, bool trailing, int *x, int *y, int *height) const {
    if(x)
        *x = 0;
    if(y)
        *y = 0;
    if(height)
        *height = line_height_;
    if(!layout_ || lines_.empty())
        return false;

    byte = std::clamp(byte, 0, (int)text_.size());
    const int u16 = byte_to_u16_.empty() ? 0 : byte_to_u16_[(size_t)byte];

    FLOAT point_x = 0.0f;
    FLOAT point_y = 0.0f;
    DWRITE_HIT_TEST_METRICS metrics = {};
    if(FAILED(layout_->HitTestTextPosition((UINT32)std::clamp(u16, 0, utf16_length_), trailing ? TRUE : FALSE,
        &point_x, &point_y, &metrics))) {
        return false;
    }

    if(x)
        *x = (int)std::lround(point_x);
    if(y)
        *y = (int)std::lround(metrics.height > 0.0f ? metrics.top : point_y);
    if(height)
        *height = metrics.height > 0.5f ? (int)std::lround(metrics.height) : line_height_;
    return true;
}

void TextLayout::selection_rects(int byte_lo, int byte_hi, std::vector<IntRect> &out) const {
    out.clear();
    if(!layout_ || lines_.empty())
        return;

    byte_lo = std::clamp(byte_lo, 0, (int)text_.size());
    byte_hi = std::clamp(byte_hi, 0, (int)text_.size());
    if(byte_lo >= byte_hi)
        return;

    const int u16_lo = byte_to_u16_[(size_t)byte_lo];
    const int u16_hi = byte_to_u16_[(size_t)byte_hi];
    if(u16_lo >= u16_hi)
        return;

    UINT32 count = 0;
    if(FAILED(layout_->HitTestTextRange((UINT32)u16_lo, (UINT32)(u16_hi - u16_lo), 0.0f, 0.0f,
        nullptr, 0, &count)) || count == 0) {
        return;
    }

    std::vector<DWRITE_HIT_TEST_METRICS> metrics(count);
    if(FAILED(layout_->HitTestTextRange((UINT32)u16_lo, (UINT32)(u16_hi - u16_lo), 0.0f, 0.0f,
        metrics.data(), count, &count))) {
        return;
    }

    for(UINT32 i = 0; i < count; ++i) {
        const DWRITE_HIT_TEST_METRICS &m = metrics[i];
        if(m.width <= 0.0f || m.height <= 0.0f)
            continue;
        IntRect rect;
        rect.x = (int)std::lround(m.left);
        rect.y = (int)std::lround(m.top);
        rect.width = (int)std::lround(m.width);
        rect.height = (int)std::lround(m.height);
        if(rect.width > 0 && rect.height > 0)
            out.push_back(rect);
    }
}

void TextLayout::release_bitmap_target() {
    release_com(bitmap_target_);
    bitmap_width_ = 0;
    bitmap_height_ = 0;
}

void TextLayout::release_texture() {
    if(texture_) {
        mgl_context *context = mgl_get_context();
        if(context->gl.glDeleteTextures) {
            context->gl.glDeleteTextures(1, &texture_);
            texture_ = 0;
        }
    }
    texture_width_ = 0;
    texture_height_ = 0;
    texture_dirty_ = true;
}

void TextLayout::ensure_texture() {
    if(texture_ && !texture_dirty_)
        return;
    if(!layout_ || !ensure_dwrite())
        return;

    const int width = std::max(0, measured_width_);
    const int height = std::max(0, measured_height_);
    if(width <= 0 || height <= 0)
        return;

    if(!bitmap_target_ || bitmap_width_ != width || bitmap_height_ != height) {
        release_bitmap_target();
        if(!dwrite_gdi_interop)
            return;
        if(FAILED(dwrite_gdi_interop->CreateBitmapRenderTarget(nullptr, (UINT32)width, (UINT32)height, &bitmap_target_)) || !bitmap_target_)
            return;
        bitmap_width_ = width;
        bitmap_height_ = height;
    }

    bitmap_target_->SetPixelsPerDip(1.0f);

    DWRITE_MATRIX transform = { 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f };
    bitmap_target_->SetCurrentTransform(&transform);

    HDC memory_dc = bitmap_target_->GetMemoryDC();
    if(!memory_dc)
        return;

    PatBlt(memory_dc, 0, 0, width, height, BLACKNESS);
    SetBkMode(memory_dc, TRANSPARENT);

    BitmapTextRenderer renderer(bitmap_target_, dwrite_rendering_params, RGB(255, 255, 255));
    const HRESULT draw_result = layout_->Draw(nullptr, &renderer, 0.0f, 0.0f);
    if(FAILED(draw_result)) {
        fprintf(stderr, "mgl warning: IDWriteTextLayout::Draw failed (0x%08lx)\n", (unsigned long)draw_result);
        return;
    }

    std::vector<uint8_t> rgba((size_t)width * (size_t)height * 4, 0);
    HBITMAP bitmap = (HBITMAP)GetCurrentObject(memory_dc, OBJ_BITMAP);
    DIBSECTION dib = {};
    bool have_dib = false;
    if(bitmap && GetObjectW(bitmap, (int)sizeof(dib), &dib) == (int)sizeof(dib) &&
       dib.dsBm.bmBits && dib.dsBm.bmBitsPixel == 32) {
        have_dib = true;
    }

    std::vector<uint32_t> fallback_pixels;
    if(!have_dib) {
        BITMAPINFO bmi = {};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = width;
        bmi.bmiHeader.biHeight = -height;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        fallback_pixels.assign((size_t)width * (size_t)height, 0);
        if(!bitmap || GetDIBits(memory_dc, bitmap, 0, (UINT)height, fallback_pixels.data(), &bmi, DIB_RGB_COLORS) == 0)
            return;
    }

    /* IDWriteBitmapRenderTarget always stores pixels top-down in bmBits even
       when GetObjectW reports a positive biHeight, and the GetDIBits fallback
       above requests -height (also top-down). */
    const int stride = have_dib ? (int)(dib.dsBm.bmWidthBytes / 4) : width;
    const uint8_t *base = have_dib ? (const uint8_t *)dib.dsBm.bmBits : nullptr;

    for(int y = 0; y < height; ++y) {
        const int source_row = y;
        for(int x = 0; x < width; ++x) {
            uint8_t b = 0, g = 0, r = 0, a = 0;
            if(have_dib && base) {
                const uint32_t *row = (const uint32_t *)(base + (size_t)source_row * (size_t)stride * 4u);
                const uint32_t pixel = row[x];
                b = (uint8_t)(pixel & 0xFF);
                g = (uint8_t)((pixel >> 8) & 0xFF);
                r = (uint8_t)((pixel >> 16) & 0xFF);
                a = (uint8_t)((pixel >> 24) & 0xFF);
            } else {
                const uint32_t pixel = fallback_pixels[(size_t)source_row * (size_t)width + (size_t)x];
                b = (uint8_t)(pixel & 0xFF);
                g = (uint8_t)((pixel >> 8) & 0xFF);
                r = (uint8_t)((pixel >> 16) & 0xFF);
                a = (uint8_t)((pixel >> 24) & 0xFF);
            }

            uint8_t coverage = std::max(std::max(r, g), b);
            if(coverage == 0 && a != 0)
                coverage = a;
            else if(a != 0 && a != 255)
                coverage = std::min(coverage, a);
            const size_t destination = ((size_t)y * (size_t)width + (size_t)x) * 4u;
            rgba[destination + 0] = 255;
            rgba[destination + 1] = 255;
            rgba[destination + 2] = 255;
            rgba[destination + 3] = coverage;
        }
    }

    mgl_context *context = mgl_get_context();
    if(!context->gl.glGenTextures || !context->gl.glBindTexture || !context->gl.glTexImage2D)
        return;

    if(!texture_)
        context->gl.glGenTextures(1, &texture_);
    if(!texture_)
        return;

    context->gl.glBindTexture(GL_TEXTURE_2D, texture_);
    context->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    context->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    context->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    context->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    context->gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());

    texture_width_ = width;
    texture_height_ = height;
    texture_dirty_ = false;
}

void TextLayout::draw(float x, float y, mgl_color color) {
    if(!layout_ || text_.empty())
        return;

    ensure_texture();
    if(!texture_)
        return;

    mgl_context *context = mgl_get_context();
    if(!context->gl.glBindTexture || !context->gl.glColor4ub)
        return;

    const int draw_x = (int)std::lround(x);
    const int draw_y = (int)std::lround(y);
    const int draw_w = texture_width_;
    const int draw_h = texture_height_;

    context->gl.glMatrixMode(GL_TEXTURE);
    context->gl.glLoadIdentity();
    context->gl.glMatrixMode(GL_MODELVIEW);
    context->gl.glBindTexture(GL_TEXTURE_2D, texture_);
    context->gl.glColor4ub(color.r, color.g, color.b, color.a);
    context->gl.glBegin(GL_QUADS);
        context->gl.glTexCoord2f(0.0f, 0.0f);
        context->gl.glVertex3f((float)draw_x, (float)draw_y, 0.0f);
        context->gl.glTexCoord2f(1.0f, 0.0f);
        context->gl.glVertex3f((float)(draw_x + draw_w), (float)draw_y, 0.0f);
        context->gl.glTexCoord2f(1.0f, 1.0f);
        context->gl.glVertex3f((float)(draw_x + draw_w), (float)(draw_y + draw_h), 0.0f);
        context->gl.glTexCoord2f(0.0f, 1.0f);
        context->gl.glVertex3f((float)draw_x, (float)(draw_y + draw_h), 0.0f);
    context->gl.glEnd();

    mgl_texture_use(nullptr);
}

int TextLayout::parse_font_size_px(const char *font_desc) {
    const ParsedFont parsed = parse_font(font_desc);
    return (int)std::lround(parsed.size_px);
}

bool TextLayout::default_font_name(char *buffer, size_t buffer_size) {
    if(!buffer || buffer_size == 0)
        return false;
    buffer[0] = '\0';
    const std::string name = default_font_name_string();
    if(name.empty())
        return false;
    const size_t copy_count = std::min(buffer_size - 1, name.size());
    memcpy(buffer, name.data(), copy_count);
    buffer[copy_count] = '\0';
    return true;
}

} // namespace mglwin
