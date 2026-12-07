#include <mglpp/graphics/Image.hpp>
#include <mglpp/graphics/Texture.hpp>
#include <mglpp/graphics/Shader.hpp>
#include <mglpp/graphics/Sprite.hpp>
#include <mglpp/graphics/Rectangle.hpp>
#include <mglpp/graphics/VertexBuffer.hpp>
#include <mglpp/graphics/Text.hpp>
#include <mglpp/graphics/TextEdit.hpp>
#include <mglpp/window/Window.hpp>
#include <mglpp/window/Event.hpp>

extern "C" {
#include <mgl/mgl.h>
}

#include <string.h>
#include <utility>

namespace mgl {

    /* ---- Image ------------------------------------------------------------ */
    Image::Image() {
        memset(&image, 0, sizeof(image));
    }

    Image::~Image() {
        mgl_image_unload(&image);
    }

    bool Image::load_from_file(const char *filepath) {
        if(image.data) {
            mgl_image_unload(&image);
            memset(&image, 0, sizeof(image));
        }
        return mgl_image_load_from_file(&image, filepath) == 0;
    }

    bool Image::load_from_memory(const unsigned char *data, size_t size) {
        if(image.data) {
            mgl_image_unload(&image);
            memset(&image, 0, sizeof(image));
        }
        return mgl_image_load_from_memory(&image, data, size) == 0;
    }

    unsigned char* Image::data() { return image.data; }
    size_t Image::get_byte_size() { return mgl_image_get_size(&image); }
    vec2i Image::get_size() const { return { image.width, image.height }; }
    int Image::get_num_channels() const { return mgl_image_get_num_channels(&image); }
    mgl_image* Image::internal_image() { return &image; }

    /* ---- Texture ---------------------------------------------------------- */
    Texture::Texture() {
        memset(&texture, 0, sizeof(mgl_texture));
    }

    Texture::Texture(unsigned int gl_texture_id, mgl_texture_format format, const ReferenceOptions reference_options) {
        memset(&texture, 0, sizeof(mgl_texture));
        const mgl_texture_reference_options texture_reference_options = {
            reference_options.pixel_coordinates,
            reference_options.scale_type
        };
        mgl_texture_init_reference_existing_gl_texture(&texture, gl_texture_id, format, &texture_reference_options);
    }

    Texture::Texture(Texture &&other) {
        memcpy(&texture, &other.texture, sizeof(mgl_texture));
        owned = other.owned;
        other.texture.id = 0;
        other.owned = false;
    }

    Texture& Texture::operator=(Texture &&other) {
        if(this == &other)
            return *this;
        if(owned)
            mgl_texture_unload(&texture);
        memcpy(&texture, &other.texture, sizeof(mgl_texture));
        owned = other.owned;
        other.texture.id = 0;
        other.owned = false;
        return *this;
    }

    Texture::~Texture() {
        if(owned)
            mgl_texture_unload(&texture);
    }

    Texture Texture::reference(mgl_texture ref) {
        Texture instance;
        instance.texture = ref;
        instance.owned = false;
        return instance;
    }

    bool Texture::load_from_file(const char *filepath, const LoadOptions load_options) {
        if(texture.id)
            clear();
        if(mgl_texture_init(&texture) != 0)
            return false;

        const mgl_texture_load_options texture_load_options = {
            load_options.compressed,
            load_options.pixel_coordinates,
            load_options.scale_type
        };
        if(mgl_texture_load_from_file(&texture, filepath, &texture_load_options) == 0)
            return true;
        clear();
        return false;
    }

    bool Texture::load_from_image(Image &image, const LoadOptions load_options) {
        if(texture.id)
            clear();
        if(mgl_texture_init(&texture) != 0)
            return false;

        const mgl_texture_load_options texture_load_options = {
            load_options.compressed,
            load_options.pixel_coordinates,
            load_options.scale_type
        };
        if(mgl_texture_load_from_image(&texture, image.internal_image(), &texture_load_options) == 0)
            return true;
        clear();
        return false;
    }

    bool Texture::load_from_memory(const unsigned char *data, int width, int height, mgl_image_format format, LoadOptions load_options) {
        if(texture.id)
            clear();
        if(mgl_texture_init(&texture) != 0)
            return false;

        const mgl_texture_load_options texture_load_options = {
            load_options.compressed,
            load_options.pixel_coordinates,
            load_options.scale_type
        };
        if(mgl_texture_load_from_memory(&texture, data, width, height, format, &texture_load_options) == 0)
            return true;
        clear();
        return false;
    }

    void Texture::clear() {
        if(owned)
            mgl_texture_unload(&texture);
        memset(&texture, 0, sizeof(mgl_texture));
        owned = true;
    }

    vec2i Texture::get_size() const { return { texture.width, texture.height }; }
    bool Texture::is_valid() const { return texture.id != 0; }
    mgl_texture* Texture::internal_texture() { return &texture; }

    /* ---- Shader ----------------------------------------------------------- */
    Shader::Shader() {
        shader_program.id = 0;
    }

    Shader::~Shader() {
        mgl_shader_program_deinit(&shader_program);
    }

    bool Shader::load_from_file(const char *filepath, Type type) {
        if(shader_program.id) {
            mgl_shader_program_deinit(&shader_program);
            shader_program.id = 0;
        }
        if(mgl_shader_program_init(&shader_program) != 0)
            return false;
        if(mgl_shader_program_add_shader_from_file(&shader_program, filepath, (mgl_shader_type)type) != 0)
            return false;
        return mgl_shader_program_finalize(&shader_program) == 0;
    }

    bool Shader::set_uniform(const char *name, float value) {
        return mgl_shader_program_set_uniform_float(&shader_program, name, value) == 0;
    }

    bool Shader::set_uniform(const char *name, vec2f value) {
        return mgl_shader_program_set_uniform_vec2f(&shader_program, name, { value.x, value.y }) == 0;
    }

    bool Shader::set_uniform(const char *name, Color color) {
        return mgl_shader_program_set_uniform_color(&shader_program, name, { color.r, color.g, color.b, color.a }) == 0;
    }

    bool Shader::is_valid() const {
        return shader_program.id != 0;
    }

    void Shader::use(Shader *shader) {
        if(shader)
            mgl_shader_program_use(&shader->shader_program);
        else
            mgl_shader_program_use(nullptr);
    }

    /* ---- Rectangle -------------------------------------------------------- */
    Rectangle::Rectangle() : Rectangle(vec2f(0.0f, 0.0f), vec2f(0.0f, 0.0f)) {}
    Rectangle::Rectangle(vec2f size) : Rectangle(vec2f(0.0f, 0.0f), size) {}

    Rectangle::Rectangle(vec2f position, vec2f size) {
        rectangle.color = mgl_color{255, 255, 255, 255};
        rectangle.position = mgl_vec2f{position.x, position.y};
        rectangle.size = mgl_vec2f{size.x, size.y};
    }

    void Rectangle::set_position(vec2f position) {
        rectangle.position = mgl_vec2f{position.x, position.y};
    }

    void Rectangle::set_color(Color color) {
        rectangle.color = mgl_color{color.r, color.g, color.b, color.a};
    }

    vec2f Rectangle::get_position() const {
        return { rectangle.position.x, rectangle.position.y };
    }

    void Rectangle::set_size(vec2f size) {
        rectangle.size = mgl_vec2f{size.x, size.y};
    }

    vec2f Rectangle::get_size() const {
        return { rectangle.size.x, rectangle.size.y };
    }

    void Rectangle::draw(Window&) {
        mgl_rectangle_draw(mgl_get_context(), &rectangle);
    }

    /* ---- Sprite ----------------------------------------------------------- */
    Sprite::Sprite() : Sprite(nullptr) {}

    Sprite::Sprite(Texture *texture, vec2f position) : texture(texture) {
        mgl_sprite_init(&sprite, texture ? texture->internal_texture() : nullptr);
        set_position(position);
    }

    Sprite::~Sprite() {
    }

    void Sprite::set_texture(Texture *texture) {
        this->texture = texture;
        mgl_sprite_set_texture(&sprite, texture ? texture->internal_texture() : nullptr);
    }

    void Sprite::set_position(vec2f position) {
        mgl_sprite_set_position(&sprite, mgl_vec2f{position.x, position.y});
    }

    void Sprite::set_color(Color color) {
        mgl_sprite_set_color(&sprite, mgl_color{color.r, color.g, color.b, color.a});
    }

    vec2f Sprite::get_position() const {
        return { sprite.position.x, sprite.position.y };
    }

    vec2f Sprite::get_size() const {
        const mgl_vec2f size = mgl_sprite_get_size(&sprite);
        return { size.x, size.y };
    }

    void Sprite::set_scale(vec2f scale) {
        sprite.scale = mgl_vec2f{scale.x, scale.y};
    }

    void Sprite::set_scale(float scale) {
        sprite.scale = mgl_vec2f{scale, scale};
    }

    void Sprite::set_size(vec2f size) {
        mgl_sprite_set_size(&sprite, mgl_vec2f{size.x, size.y});
    }

    void Sprite::set_width(float width) {
        mgl_sprite_set_width(&sprite, width);
    }

    void Sprite::set_height(float height) {
        mgl_sprite_set_height(&sprite, height);
    }

    void Sprite::set_rotation(float degrees) {
        mgl_sprite_set_rotation(&sprite, degrees);
    }

    void Sprite::set_origin(vec2f origin) {
        mgl_sprite_set_origin(&sprite, mgl_vec2f{origin.x, origin.y});
    }

    vec2f Sprite::get_scale() const {
        return { sprite.scale.x, sprite.scale.y };
    }

    const Texture* Sprite::get_texture() const {
        return texture;
    }

    void Sprite::draw(Window&) {
        mgl_sprite_draw(mgl_get_context(), &sprite);
    }

    /* ---- VertexBuffer ----------------------------------------------------- */
    VertexBuffer::VertexBuffer() : texture(nullptr) {
        mgl_vertex_buffer_init(&vertex_buffer);
    }

    VertexBuffer::~VertexBuffer() {
        mgl_vertex_buffer_deinit(&vertex_buffer);
    }

    void VertexBuffer::set_position(vec2f position) {
        mgl_vertex_buffer_set_position(&vertex_buffer, mgl_vec2f{position.x, position.y});
    }

    void VertexBuffer::set_color(Color color) {
        (void)color;
    }

    vec2f VertexBuffer::get_position() const {
        return { vertex_buffer.position.x, vertex_buffer.position.y };
    }

    void VertexBuffer::set_texture(Texture *texture) {
        this->texture = texture;
    }

    const Texture* VertexBuffer::get_texture() const {
        return texture;
    }

    size_t VertexBuffer::size() const {
        return vertex_buffer.vertex_count;
    }

    bool VertexBuffer::update(const Vertex *vertices, size_t vertex_count, PrimitiveType primitive_type, Usage usage) {
        return mgl_vertex_buffer_update(&vertex_buffer, (const mgl_vertex*)vertices, vertex_count,
            (mgl_primitive_type)primitive_type, (mgl_vertex_buffer_usage)usage) == 0;
    }

    void VertexBuffer::draw(Window&) {
        mgl_vertex_buffer_draw(mgl_get_context(), &vertex_buffer, texture ? texture->internal_texture() : nullptr);
    }

    /* ---- Text ------------------------------------------------------------- */
    Text::Text() {
        mgl_text_init(&text, "", 0, "Sans 12");
        initialized = true;
    }

    Text::Text(std::string_view str, const char *font_desc) : Text(std::move(str), vec2f(0.0f, 0.0f), font_desc) {}

    Text::Text(std::string_view str, vec2f position, const char *font_desc) {
        mgl_text_init(&text, str.data(), (int)str.size(), font_desc);
        mgl_text_set_position(&text, mgl_vec2f{position.x, position.y});
        initialized = true;
    }

    Text::Text(const Text &other) {
        mgl_text_copy(&other.text, &text);
        initialized = true;
    }

    Text& Text::operator=(const Text &other) {
        if(this == &other)
            return *this;
        if(initialized)
            mgl_text_deinit(&text);
        mgl_text_copy(&other.text, &text);
        initialized = true;
        return *this;
    }

    Text::Text(Text &&other) {
        if(initialized)
            mgl_text_deinit(&text);
        text = other.text;
        memset(&other.text, 0, sizeof(other.text));
        initialized = true;
        other.initialized = false;
    }

    Text::~Text() {
        if(initialized)
            mgl_text_deinit(&text);
        initialized = false;
    }

    void Text::set_position(vec2f position) {
        mgl_text_set_position(&text, mgl_vec2f{position.x, position.y});
    }

    vec2f Text::get_position() const {
        return { text.position.x, text.position.y };
    }

    int Text::get_font_size() const {
        return mgl_text_get_font_size(&text);
    }

    void Text::set_color(Color color) {
        mgl_text_set_color(&text, mgl_color{color.r, color.g, color.b, color.a});
    }

    void Text::set_wrap_width(int width) {
        mgl_text_set_wrap_width(&text, width);
    }

    void Text::set_max_rows(unsigned int max_rows) {
        mgl_text_set_max_rows(&text, (int)max_rows);
    }

    FloatRect Text::get_bounds() {
        const mgl_vec2i size = mgl_text_get_size(&text);
        return FloatRect(get_position(), { (float)size.x, (float)size.y });
    }

    void Text::set_string(std::string_view str) {
        mgl_text_set_string(&text, str.data(), (int)str.size());
    }

    std::string_view Text::get_string() const {
        int len = 0;
        const char *str = mgl_text_get_string(&text, &len);
        return { str, (size_t)len };
    }

    void Text::append_string(std::string_view str) {
        std::string text_value{get_string()};
        text_value += str;
        set_string(text_value);
    }

    char Text::operator[](size_t index) const {
        return get_string()[index];
    }

    vec2f Text::find_character_pos(size_t index) const {
        const mgl_vec2f pos = mgl_text_find_character_pos(&text, (int)index);
        return vec2f(pos.x, pos.y);
    }

    mgl_index_codepoint_pair Text::find_closest_caret_index_by_position(mgl::vec2f position) const {
        return mgl_text_find_closest_caret_index_by_position(&text, mgl_vec2f{position.x, position.y});
    }

    void Text::draw(Window&) {
        mgl_text_draw(&text);
    }

    int Text::get_font_size_from_font_description(const char *font_desc) {
        return mgl_text_get_font_size_from_font_description(font_desc);
    }

    std::string Text::get_default_font_name() {
        char default_font_name[128] = {};
        mgl_text_get_default_font_name(default_font_name, sizeof(default_font_name));
        return default_font_name;
    }

    /* ---- TextEdit --------------------------------------------------------- */
    TextEdit::TextEdit(const char *font_str, int wrap_width) {
        mgl_text_edit_init(&text_edit, font_str, wrap_width);
        draw_color = Color(255, 255, 255, 255);
        initialized = true;
    }

    TextEdit::TextEdit(TextEdit &&other) {
        text_edit = other.text_edit;
        draw_color = other.draw_color;
        initialized = other.initialized;
        memset(&other.text_edit, 0, sizeof(other.text_edit));
        other.initialized = false;
    }

    TextEdit& TextEdit::operator=(TextEdit &&other) {
        if(this == &other)
            return *this;
        if(initialized)
            mgl_text_edit_deinit(&text_edit);
        text_edit = other.text_edit;
        draw_color = other.draw_color;
        initialized = other.initialized;
        memset(&other.text_edit, 0, sizeof(other.text_edit));
        other.initialized = false;
        return *this;
    }

    TextEdit::~TextEdit() {
        if(initialized)
            mgl_text_edit_deinit(&text_edit);
        initialized = false;
    }

    void TextEdit::set_position(vec2f position) {
        mgl_text_edit_set_position(&text_edit, mgl_vec2f{position.x, position.y});
    }

    vec2f TextEdit::get_position() const {
        const mgl_vec2f pos = mgl_text_edit_get_position(const_cast<mgl_text_edit*>(&text_edit));
        return { pos.x, pos.y };
    }

    void TextEdit::set_color(Color color) {
        draw_color = color;
    }

    void TextEdit::set_single_paragraph_mode(bool setting) {
        mgl_text_edit_set_single_paragraph_mode(&text_edit, setting);
    }

    void TextEdit::set_number_mode(bool enabled, double min_val, double max_val, int max_decimals) {
        mgl_text_edit_set_number_mode(&text_edit, enabled, min_val, max_val);
        mgl_text_edit_set_number_max_decimals(&text_edit, max_decimals);
    }

    void TextEdit::clamp_number() {
        mgl_text_edit_clamp_number(&text_edit);
    }

    void TextEdit::set_mask_char(uint32_t mask_char) {
        mgl_text_edit_set_mask_char(&text_edit, mask_char);
    }

    void TextEdit::set_masked(bool masked) {
        mgl_text_edit_set_masked(&text_edit, masked);
    }

    bool TextEdit::is_masked() const {
        return mgl_text_edit_is_masked(&text_edit);
    }

    void TextEdit::set_text(const char *text) {
        mgl_text_edit_set_text(&text_edit, text);
    }

    void TextEdit::insert(std::string_view str) {
        mgl_text_edit_insert(&text_edit, str.data(), (int)str.size());
    }

    void TextEdit::delete_text(int direction, int count) {
        mgl_text_edit_delete(&text_edit, direction, count);
    }

    std::string_view TextEdit::get_text() const {
        const char *str = mgl_text_edit_text(&text_edit);
        const int len = mgl_text_edit_len(&text_edit);
        return { str, (size_t)len };
    }

    int TextEdit::get_length() const {
        return mgl_text_edit_len(&text_edit);
    }

    mgl_range TextEdit::get_selection() const {
        return mgl_text_edit_get_selection(&text_edit);
    }

    void TextEdit::move_left(bool extend_selection) {
        mgl_text_edit_move_left(&text_edit, extend_selection);
    }

    void TextEdit::move_right(bool extend_selection) {
        mgl_text_edit_move_right(&text_edit, extend_selection);
    }

    void TextEdit::move_word_left(bool extend_selection) {
        mgl_text_edit_move_word_left(&text_edit, extend_selection);
    }

    void TextEdit::move_word_right(bool extend_selection) {
        mgl_text_edit_move_word_right(&text_edit, extend_selection);
    }

    void TextEdit::delete_word(int direction) {
        mgl_text_edit_delete_word(&text_edit, direction);
    }

    void TextEdit::move_vertical(int direction, bool extend_selection) {
        mgl_text_edit_move_vertical(&text_edit, direction, extend_selection);
    }

    void TextEdit::move_home(bool extend_selection) {
        mgl_text_edit_move_home(&text_edit, extend_selection);
    }

    void TextEdit::move_end(bool extend_selection) {
        mgl_text_edit_move_end(&text_edit, extend_selection);
    }

    void TextEdit::set_caret_from_mouse(int mouse_x, int mouse_y, bool extend_selection) {
        mgl_text_edit_set_caret_from_mouse(&text_edit, mouse_x, mouse_y, extend_selection);
    }

    bool TextEdit::is_focused() const {
        return mgl_text_edit_is_focused(&text_edit);
    }

    void TextEdit::set_focused(bool focused) {
        mgl_text_edit_set_focused(&text_edit, focused);
    }

    bool TextEdit::handle_event(const Event &event) {
        return mgl_text_edit_handle_event(&text_edit, reinterpret_cast<const mgl_event*>(&event));
    }

    void TextEdit::sync() {
        mgl_text_edit_sync(&text_edit);
    }

    vec2i TextEdit::get_size(bool use_wrap_width) {
        const mgl_vec2i size = mgl_text_edit_get_size(&text_edit, use_wrap_width);
        return { size.x, size.y };
    }

    void TextEdit::set_margins(int left, int top, int right, int bottom) {
        mgl_text_edit_set_margins(&text_edit, left, top, right, bottom);
    }

    void TextEdit::draw(Window&) {
        mgl_text_edit_draw(&text_edit, mgl_color{draw_color.r, draw_color.g, draw_color.b, draw_color.a});
    }
}
