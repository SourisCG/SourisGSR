#include "../../include/gui/ControllerHotkeyButton.hpp"
#include "../../include/gui/Utils.hpp"
#include "../../include/Theme.hpp"
#include <mglpp/window/Window.hpp>
#include <mglpp/window/Event.hpp>
#include <mglpp/graphics/Sprite.hpp>
#include <mglpp/system/FloatRect.hpp>

namespace gsr {
    static const float padding_top_scale = 0.004629f;
    static const float padding_bottom_scale = 0.004629f;
    static const float padding_left_scale = 0.007f;
    static const float padding_right_scale = 0.007f;
    // Relative to the text height
    static const float icon_height_scale = 1.3f;
    // Relative to the icon height
    static const float plus_spacing_scale = 0.15f;

    ControllerButtonsText::ControllerButtonsText(const char *font_desc) : plus_text("+", font_desc) {

    }

    void ControllerButtonsText::set_buttons(uint32_t buttons, ControllerButtonIcons icons) {
        this->buttons = buttons;
        this->icons = icons;
    }

    uint32_t ControllerButtonsText::get_buttons() const {
        return buttons;
    }

    void ControllerButtonsText::draw(mgl::Window &window, mgl::vec2f position, float icon_height) {
        const int plus_spacing = plus_spacing_scale * icon_height;
        bool first_button = true;
        controller_buttons_for_each(buttons, [&](ControllerButton button) {
            if(!first_button) {
                position.x += plus_spacing;
                plus_text.set_position(mgl::vec2f(position.x, position.y + icon_height * 0.5f - plus_text.get_bounds().size.y * 0.5f).floor());
                window.draw(plus_text);
                position.x += plus_text.get_bounds().size.x + plus_spacing;
            }
            first_button = false;

            mgl::Texture *texture = get_controller_button_texture(button, icons);
            if(!texture || !texture->is_valid())
                return;

            mgl::Sprite sprite(texture, position.floor());
            sprite.set_height((int)icon_height);
            window.draw(sprite);
            position.x += sprite.get_size().x;
        });
    }

    mgl::vec2f ControllerButtonsText::get_size(float icon_height) {
        const int plus_spacing = plus_spacing_scale * icon_height;
        mgl::vec2f size(0.0f, icon_height);
        bool first_button = true;
        controller_buttons_for_each(buttons, [&](ControllerButton button) {
            if(!first_button)
                size.x += plus_spacing + plus_text.get_bounds().size.x + plus_spacing;
            first_button = false;

            mgl::Texture *texture = get_controller_button_texture(button, icons);
            if(!texture || !texture->is_valid())
                return;

            mgl::Sprite sprite(texture);
            sprite.set_height((int)icon_height);
            size.x += sprite.get_size().x;
        });
        return size;
    }

    ControllerHotkeyButton::ControllerHotkeyButton(const char *font_desc, mgl::Color bg_color) :
        bg_color(bg_color), height_text("+", font_desc), buttons_text(font_desc)
    {

    }

    bool ControllerHotkeyButton::on_event(mgl::Event &event, mgl::Window&, mgl::vec2f offset) {
        if(!visible)
            return true;

        const mgl::vec2f item_size = get_size().floor();
        if(event.type == mgl::Event::MouseButtonPressed && event.mouse_button.button == mgl::Mouse::Left) {
            const bool clicked_inside = mgl::FloatRect(position + offset, item_size).contains({ (float)event.mouse_button.x, (float)event.mouse_button.y });
            if(clicked_inside) {
                if(on_click)
                    on_click();
                return false;
            }
        }
        return true;
    }

    void ControllerHotkeyButton::draw(mgl::Window &window, mgl::vec2f offset) {
        if(!visible)
            return;

        const mgl::vec2f draw_pos = (position + offset).floor();
        const mgl::vec2f item_size = get_size().floor();
        const bool mouse_inside = mgl::FloatRect(draw_pos, item_size).contains(window.get_mouse_position().to_vec2f()) && !has_parent_with_selected_child_widget();
        draw_rectangle(window, draw_pos, item_size, bg_color);

        const float icon_height = (int)(height_text.get_bounds().size.y * icon_height_scale);
        const mgl::vec2f buttons_size = buttons_text.get_size(icon_height);
        buttons_text.draw(window, (draw_pos + item_size * 0.5f - buttons_size * 0.5f).floor(), icon_height);

        if(mouse_inside)
            draw_rectangle_outline(window, draw_pos, item_size, get_color_theme().tint_color, std::max(1.0f, 0.0015f * get_theme().window_height));
    }

    mgl::vec2f ControllerHotkeyButton::get_size() {
        if(!visible)
            return {0.0f, 0.0f};

        const int padding_left = padding_left_scale * get_theme().window_height;
        const int padding_right = padding_right_scale * get_theme().window_height;
        const float icon_height = (int)(height_text.get_bounds().size.y * icon_height_scale);
        return mgl::vec2f(padding_left + buttons_text.get_size(icon_height).x + padding_right, get_button_height());
    }

    void ControllerHotkeyButton::set_buttons(uint32_t buttons, ControllerButtonIcons icons) {
        buttons_text.set_buttons(buttons, icons);
    }

    uint32_t ControllerHotkeyButton::get_buttons() const {
        return buttons_text.get_buttons();
    }

    float ControllerHotkeyButton::get_button_height() {
        const int padding_top = padding_top_scale * get_theme().window_height;
        const int padding_bottom = padding_bottom_scale * get_theme().window_height;
        const float icon_height = (int)(height_text.get_bounds().size.y * icon_height_scale);
        return padding_top + icon_height + padding_bottom;
    }
}
