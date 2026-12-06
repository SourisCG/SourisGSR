#pragma once

#include "Widget.hpp"

#include <mglpp/graphics/Text.hpp>
#include <mglpp/graphics/Sprite.hpp>
#include <mglpp/system/FloatRect.hpp>

#include <functional>
#include <string_view>

namespace gsr {
    class NavigationBar : public Widget {
    public:
        NavigationBar(std::string_view text, float width);
        NavigationBar(const NavigationBar&) = delete;
        NavigationBar& operator=(const NavigationBar&) = delete;

        bool on_event(mgl::Event &event, mgl::Window &window, mgl::vec2f offset) override;
        void draw(mgl::Window &window, mgl::vec2f offset) override;

        mgl::vec2f get_size() override;
        void set_width(float width);

        void set_text(std::string_view text);
        std::string_view get_text() const;

        std::function<void()> on_navigate_up;
    private:
        mgl::FloatRect get_up_arrow_rect(mgl::vec2f draw_pos);
    private:
        float width = 0.0f;
        mgl::Text text;
        mgl::Sprite up_arrow_sprite;
    };
}
