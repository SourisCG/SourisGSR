#pragma once

#include <mglpp/graphics/Color.hpp>
#include <mglpp/system/FloatRect.hpp>

namespace mgl {
    class Window;
    class Texture;
}

namespace gsr {
    float get_media_controls_padding();
    float get_media_controls_height();
    float get_media_icon_size();
    float get_media_track_height();
    float get_volume_track_width();

    void draw_media_track(mgl::Window &window, mgl::FloatRect track, double fraction, mgl::Color fill_color);
    void draw_media_button(mgl::Window &window, mgl::FloatRect rect, mgl::Texture *texture, bool hovered);
    bool is_in_media_track_area(mgl::FloatRect track, mgl::FloatRect area, mgl::vec2f point);
    double get_media_track_fraction(mgl::FloatRect track, float x);
}
