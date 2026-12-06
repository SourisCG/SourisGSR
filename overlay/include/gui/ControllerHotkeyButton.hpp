#pragma once

#include "Widget.hpp"
#include "../Theme.hpp"
#include <functional>

#include <mglpp/graphics/Color.hpp>
#include <mglpp/graphics/Text.hpp>

namespace gsr {
    // Draws controller buttons as icons separated by +
    class ControllerButtonsText {
    public:
        ControllerButtonsText(const char *font_desc);

        void set_buttons(uint32_t buttons, ControllerButtonIcons icons);
        uint32_t get_buttons() const;

        void draw(mgl::Window &window, mgl::vec2f position, float icon_height);
        // The width is 0 if there are no buttons
        mgl::vec2f get_size(float icon_height);
    private:
        mgl::Text plus_text;
        uint32_t buttons = 0;
        ControllerButtonIcons icons = ControllerButtonIcons::XBOX;
    };

    // A button that displays a controller hotkey
    class ControllerHotkeyButton : public Widget {
    public:
        ControllerHotkeyButton(const char *font_desc, mgl::Color bg_color);
        ControllerHotkeyButton(const ControllerHotkeyButton&) = delete;
        ControllerHotkeyButton& operator=(const ControllerHotkeyButton&) = delete;

        bool on_event(mgl::Event &event, mgl::Window &window, mgl::vec2f offset) override;
        void draw(mgl::Window &window, mgl::vec2f offset) override;

        mgl::vec2f get_size() override;

        void set_buttons(uint32_t buttons, ControllerButtonIcons icons);
        uint32_t get_buttons() const;

        std::function<void()> on_click;
    private:
        float get_button_height();
    private:
        mgl::Color bg_color;
        mgl::Text height_text;
        ControllerButtonsText buttons_text;
    };
}
