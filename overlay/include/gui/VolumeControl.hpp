#pragma once

#include <mglpp/system/FloatRect.hpp>

#include <functional>

namespace mgl {
    class Window;
}

namespace gsr {
    class VolumeControl {
    public:
        static float get_width(float button_width);

        bool contains(mgl::FloatRect rect, mgl::vec2f point) const;
        bool on_mouse_pressed(mgl::FloatRect rect, mgl::vec2f mouse_pos);
        void on_mouse_moved(mgl::FloatRect rect, float mouse_x);
        void on_mouse_released();
        void draw(mgl::Window &window, mgl::FloatRect rect, mgl::vec2f mouse_pos) const;

        void set_volume(double volume);
        double get_volume() const;
        bool is_dragging() const;

        std::function<void(double volume)> on_changed;
    private:
        struct Layout {
            mgl::FloatRect button;
            mgl::FloatRect track;
        };

        static Layout get_layout(mgl::FloatRect rect);
        void toggle_mute();
        void change_volume(double volume);
    private:
        double volume = 1.0;
        double volume_before_mute = 1.0;
        bool dragging = false;
    };
}
