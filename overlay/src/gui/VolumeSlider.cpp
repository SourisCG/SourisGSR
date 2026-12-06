#include "../../include/gui/VolumeSlider.hpp"
#include "../../include/gui/MediaControls.hpp"

#include <mglpp/window/Event.hpp>
#include <mglpp/window/Window.hpp>

namespace gsr {
    VolumeSlider::VolumeSlider() {
        size = mgl::vec2f(VolumeControl::get_width(get_media_controls_height()), get_media_icon_size());
        volume_control.on_changed = [this](double volume) {
            if(on_changed)
                on_changed(volume);
        };
    }

    bool VolumeSlider::on_event(mgl::Event &event, mgl::Window&, mgl::vec2f offset) {
        if(!visible)
            return true;

        const mgl::FloatRect rect = get_rect(offset);
        if(event.type == mgl::Event::MouseButtonPressed && event.mouse_button.button == mgl::Mouse::Left)
            return !volume_control.on_mouse_pressed(rect, mgl::vec2f(event.mouse_button.x, event.mouse_button.y));

        if(!volume_control.is_dragging())
            return true;

        if(event.type == mgl::Event::MouseMoved) {
            volume_control.on_mouse_moved(rect, event.mouse_move.x);
            return false;
        }

        if(event.type == mgl::Event::MouseButtonReleased && event.mouse_button.button == mgl::Mouse::Left) {
            volume_control.on_mouse_released();
            return false;
        }
        return true;
    }

    void VolumeSlider::draw(mgl::Window &window, mgl::vec2f offset) {
        if(visible)
            volume_control.draw(window, get_rect(offset), window.get_mouse_position().to_vec2f());
    }

    mgl::vec2f VolumeSlider::get_size() {
        if(!visible)
            return {0.0f, 0.0f};
        return size;
    }

    void VolumeSlider::set_volume(double volume) {
        volume_control.set_volume(volume);
    }

    double VolumeSlider::get_volume() const {
        return volume_control.get_volume();
    }

    mgl::FloatRect VolumeSlider::get_rect(mgl::vec2f offset) const {
        return mgl::FloatRect((position + offset).floor(), size);
    }
}
