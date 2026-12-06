#pragma once

#include <mglpp/system/vec.hpp>
#include <mglpp/graphics/Color.hpp>
#include <mglpp/window/Window.hpp>

namespace mgl {
    class Window;
    class Texture;
}

namespace gsr {
    mgl::vec2i min_vec2i(mgl::vec2i a, mgl::vec2i b);
    mgl::vec2i max_vec2i(mgl::vec2i a, mgl::vec2i b);
    mgl::vec2i clamp_vec2i(mgl::vec2i value, mgl::vec2i min, mgl::vec2i max);

    void draw_rectangle(mgl::Window &window, mgl::vec2f pos, mgl::vec2f size, mgl::Color color);
    // Inner border
    void draw_rectangle_outline(mgl::Window &window, mgl::vec2f pos, mgl::vec2f size, mgl::Color color, float border_size);
    void draw_texture(mgl::Window &window, mgl::Texture *texture, mgl::vec2f pos, mgl::vec2f size);
    void draw_texture_fit(mgl::Window &window, mgl::Texture *texture, mgl::vec2f pos, mgl::vec2f size);
    void draw_rectangle_with_top_accent(mgl::Window &window, mgl::vec2f pos, mgl::vec2f size, mgl::Color color, mgl::Color accent_color, float accent_height);

    double get_frame_delta_seconds();
    void set_frame_delta_seconds(double frame_delta);

    double get_frame_start_time_seconds();
    void set_frame_start_time_seconds(double frame_start_time_seconds);

    mgl::vec2f scale_keep_aspect_ratio(mgl::vec2f from, mgl::vec2f to);
    mgl::vec2f clamp_keep_aspect_ratio(mgl::vec2f from, mgl::vec2f to);
    mgl::Scissor scissor_get_sub_area(mgl::Scissor parent, mgl::Scissor child);
}