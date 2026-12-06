#include "../../include/gui/NavigationBar.hpp"
#include "../../include/gui/Utils.hpp"
#include "../../include/Theme.hpp"

#include <mglpp/window/Window.hpp>
#include <mglpp/window/Event.hpp>

#include <algorithm>
#include <cmath>

namespace gsr {
    static const float padding_scale = 0.004629f;
    static const float up_arrow_spacing_scale = 0.01f;
    static const float up_arrow_height_scale = 0.8f;
    static const mgl::Color background_color(0, 0, 0, 120);

    NavigationBar::NavigationBar(std::string_view text, float width) :
        width(width),
        text(text, get_theme().body_font_desc.c_str()),
        up_arrow_sprite(&get_theme().up_arrow_texture)
    {
        this->text.set_max_rows(1);
    }

    bool NavigationBar::on_event(mgl::Event &event, mgl::Window&, mgl::vec2f offset) {
        if(!visible)
            return true;

        if(event.type != mgl::Event::MouseButtonPressed || event.mouse_button.button != mgl::Mouse::Left)
            return true;

        if(!get_up_arrow_rect(position + offset).contains(mgl::vec2f(event.mouse_button.x, event.mouse_button.y)))
            return true;

        if(on_navigate_up)
            on_navigate_up();
        return false;
    }

    void NavigationBar::draw(mgl::Window &window, mgl::vec2f offset) {
        if(!visible)
            return;

        const mgl::vec2f draw_pos = position + offset;
        const mgl::FloatRect up_arrow_rect = get_up_arrow_rect(draw_pos);
        const bool mouse_inside_up_arrow = up_arrow_rect.contains(window.get_mouse_position().to_vec2f()) && !has_parent_with_selected_child_widget();
        up_arrow_sprite.set_position(up_arrow_rect.position);
        up_arrow_sprite.set_color(mouse_inside_up_arrow ? get_color_theme().tint_color : mgl::Color(255, 255, 255));
        window.draw(up_arrow_sprite);

        const float padding = std::floor(padding_scale * get_theme().window_height);
        const mgl::vec2f background_size(std::floor(width - up_arrow_rect.size.x - up_arrow_spacing_scale * get_theme().window_height), get_size().y);
        draw_rectangle(window, draw_pos, background_size, background_color);

        text.set_wrap_width(std::max(1, (int)(background_size.x - padding * 4.0f)));
        text.set_color(get_color_theme().text_color);
        text.set_position((draw_pos + mgl::vec2f(padding * 2.0f, (background_size.y - text.get_bounds().size.y) * 0.5f)).floor());
        window.draw(text);
    }

    mgl::vec2f NavigationBar::get_size() {
        if(!visible)
            return {0.0f, 0.0f};

        const float padding = padding_scale * get_theme().window_height;
        return mgl::vec2f(width, text.get_bounds().size.y + padding * 2.0f).floor();
    }

    void NavigationBar::set_width(float width) {
        this->width = width;
    }

    void NavigationBar::set_text(std::string_view text) {
        this->text.set_string(text);
    }

    std::string_view NavigationBar::get_text() const {
        return text.get_string();
    }

    mgl::FloatRect NavigationBar::get_up_arrow_rect(mgl::vec2f draw_pos) {
        const float height = get_size().y;
        up_arrow_sprite.set_height((int)(height * up_arrow_height_scale));
        const mgl::vec2f up_arrow_size = up_arrow_sprite.get_size();
        return mgl::FloatRect((draw_pos + mgl::vec2f(width - up_arrow_size.x, (height - up_arrow_size.y) * 0.5f)).floor(), up_arrow_size);
    }
}
