#include "../../include/gui/VolumeControl.hpp"
#include "../../include/gui/MediaControls.hpp"
#include "../../include/Theme.hpp"

#include <algorithm>

namespace gsr {
    float VolumeControl::get_width(float button_width) {
        return button_width + get_volume_track_width();
    }

    VolumeControl::Layout VolumeControl::get_layout(mgl::FloatRect rect) {
        const float track_width = std::min(rect.size.x, get_volume_track_width());
        const float track_height = get_media_track_height();
        const float button_width = rect.size.x - track_width;
        Layout layout;
        layout.button = mgl::FloatRect(rect.position, mgl::vec2f(button_width, rect.size.y));
        layout.track = mgl::FloatRect(
            mgl::vec2f(rect.position.x + button_width, rect.position.y + (rect.size.y - track_height) * 0.5f).floor(),
            mgl::vec2f(track_width, track_height).floor());
        return layout;
    }

    bool VolumeControl::contains(mgl::FloatRect rect, mgl::vec2f point) const {
        const Layout layout = get_layout(rect);
        return layout.button.contains(point) || is_in_media_track_area(layout.track, rect, point);
    }

    bool VolumeControl::on_mouse_pressed(mgl::FloatRect rect, mgl::vec2f mouse_pos) {
        const Layout layout = get_layout(rect);
        if(layout.button.contains(mouse_pos)) {
            toggle_mute();
            return true;
        }

        if(!is_in_media_track_area(layout.track, rect, mouse_pos))
            return false;

        dragging = true;
        change_volume(get_media_track_fraction(layout.track, mouse_pos.x));
        return true;
    }

    void VolumeControl::on_mouse_moved(mgl::FloatRect rect, float mouse_x) {
        if(dragging)
            change_volume(get_media_track_fraction(get_layout(rect).track, mouse_x));
    }

    void VolumeControl::on_mouse_released() {
        dragging = false;
    }

    void VolumeControl::draw(mgl::Window &window, mgl::FloatRect rect, mgl::vec2f mouse_pos) const {
        const Layout layout = get_layout(rect);
        mgl::Texture *texture = volume > 0.0 ? &get_theme().volume_texture : &get_theme().volume_muted_texture;
        draw_media_button(window, layout.button, texture, layout.button.contains(mouse_pos));
        draw_media_track(window, layout.track, volume, get_color_theme().text_color);
    }

    void VolumeControl::set_volume(double volume) {
        this->volume = std::clamp(volume, 0.0, 1.0);
    }

    double VolumeControl::get_volume() const {
        return volume;
    }

    bool VolumeControl::is_dragging() const {
        return dragging;
    }

    void VolumeControl::toggle_mute() {
        if(volume > 0.0) {
            volume_before_mute = volume;
            change_volume(0.0);
        } else {
            change_volume(volume_before_mute > 0.0 ? volume_before_mute : 1.0);
        }
    }

    void VolumeControl::change_volume(double volume) {
        set_volume(volume);
        if(on_changed)
            on_changed(this->volume);
    }
}
