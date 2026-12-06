#include "../../include/gui/MediaControls.hpp"
#include "../../include/gui/Utils.hpp"
#include "../../include/Theme.hpp"

#include <mglpp/graphics/Sprite.hpp>
#include <mglpp/graphics/Text.hpp>
#include <mglpp/window/Window.hpp>

#include <algorithm>

namespace gsr {
    static const float padding_scale = 0.008f;
    static const float track_height_scale = 0.006f;
    static const float track_area_padding_scale = 0.01f;
    static const float button_icon_scale = 0.55f;
    static const float volume_track_width_scale = 0.06f;
    static const mgl::Color track_color(255, 255, 255, 60);

    float get_media_controls_padding() {
        return (int)(padding_scale * get_theme().window_height);
    }

    float get_media_controls_height() {
        const float text_height = mgl::Text("0:00", get_theme().body_font_desc.c_str()).get_bounds().size.y;
        return (int)(text_height + get_media_controls_padding() * 2.0f);
    }

    float get_media_icon_size() {
        return (int)(get_media_controls_height() * button_icon_scale);
    }

    float get_media_track_height() {
        return std::max(2, (int)(track_height_scale * get_theme().window_height));
    }

    float get_volume_track_width() {
        return (int)(volume_track_width_scale * get_theme().window_height);
    }

    void draw_media_track(mgl::Window &window, mgl::FloatRect track, double fraction, mgl::Color fill_color) {
        draw_rectangle(window, track.position, track.size, track_color);
        draw_rectangle(window, track.position, mgl::vec2f(track.size.x * (float)std::clamp(fraction, 0.0, 1.0), track.size.y).floor(), fill_color);
    }

    void draw_media_button(mgl::Window &window, mgl::FloatRect rect, mgl::Texture *texture, bool hovered) {
        mgl::Sprite icon(texture);
        icon.set_height((int)(rect.size.x * button_icon_scale));
        icon.set_position((rect.position + (rect.size - icon.get_size()) * 0.5f).floor());
        icon.set_color(hovered ? get_color_theme().tint_color : get_color_theme().text_color);
        window.draw(icon);
    }

    bool is_in_media_track_area(mgl::FloatRect track, mgl::FloatRect area, mgl::vec2f point) {
        const float padding = (int)(track_area_padding_scale * get_theme().window_height);
        return track.size.x > 0.0f
            && point.y >= area.position.y && point.y <= area.position.y + area.size.y
            && point.x >= track.position.x - padding && point.x <= track.position.x + track.size.x + padding;
    }

    double get_media_track_fraction(mgl::FloatRect track, float x) {
        if(track.size.x <= 1.0f)
            return 0.0;
        return std::clamp((double)(x - track.position.x) / (double)(track.size.x - 1.0f), 0.0, 1.0);
    }
}
