#include "../../include/gui/Slider.hpp"
#include "../../include/gui/Utils.hpp"
#include "../../include/Theme.hpp"
#include <mglpp/graphics/Rectangle.hpp>
#include <mglpp/window/Window.hpp>
#include <mglpp/window/Event.hpp>
#include <mglpp/system/FloatRect.hpp>
#include <mglpp/system/Clock.hpp>
#include <algorithm>
#include <cmath>
#include <utility>

namespace gsr {
    Slider::Slider(const char *font_desc, int min_val, int max_val, int default_val, float bar_width) :
        min_val(min_val), max_val(max_val), value(default_val),
        default_val(default_val), bar_width(bar_width),
        font_desc(font_desc ? font_desc : ""), value_text("", font_desc)
    {
        if(this->min_val > this->max_val)
            std::swap(this->min_val, this->max_val);
        set_value(default_val);
    }

    int Slider::get_value() const {
        return value;
    }

    int Slider::get_default_value() const {
        return default_val;
    }

    void Slider::set_value(int v) {
        v = std::max(min_val, std::min(max_val, v));
        if(v != value) {
            value = v;
            if(on_changed)
                on_changed(value);
        }
    }

    void Slider::set_meter_source(MeterSourceType type) {
        meter_source = type;
    }

    void Slider::set_meter_device_id(std::string id) {
        meter_device_id = std::move(id);
    }

    void Slider::enable_meter(bool enable) {
        meter_enabled = enable;
    }

    bool Slider::has_meter() const {
        return meter_enabled;
    }

    mgl::vec2f Slider::bar_size() const {
        const float bar_height = std::max(5.0f, 0.009f * get_theme().window_height);
        return {bar_width, bar_height};
    }

    mgl::vec2f Slider::get_size() {
        if(!visible)
            return {0.0f, 0.0f};
        // Bar + gap + numeric readout ("200%" wide).
        mgl::Text probe("200%", font_desc.c_str());
        const mgl::vec2f text_size = probe.get_bounds().size;
        const float gap = 0.006f * get_theme().window_height;
        const mgl::vec2f bar = bar_size();
        float total_h = std::max(bar.y, text_size.y);
        if(meter_enabled) {
            total_h += 9.0f; // Space for dual stereo VU meter bars
        }
        return {bar.x + gap + text_size.x, total_h};
    }

    void Slider::set_value_from_x(float x) {
        const float frac = (x - position.x) / bar_width;
        const int range = max_val - min_val;
        set_value(min_val + (int)std::round(frac * range));
    }

    bool Slider::on_event(mgl::Event &event, mgl::Window &window, mgl::vec2f offset) {
        if(!visible)
            return true;

        const mgl::vec2f draw_pos = (position + offset).floor();
        const mgl::vec2f size = get_size().floor();
        const mgl::FloatRect hit(draw_pos, {size.x, std::max(size.y, bar_size().y + 8.0f)});

        if(event.type == mgl::Event::MouseButtonPressed && event.mouse_button.button == mgl::Mouse::Left) {
            const mgl::vec2f mouse_pos = {(float)event.mouse_button.x, (float)event.mouse_button.y};
            if(hit.contains(mouse_pos)) {
                const double since_press = dbl_clock.get_elapsed_time_seconds();
                dbl_clock.restart();
                if(since_press < 0.4) {
                    set_value(default_val); // double-click resets to default 100%
                } else {
                    set_value_from_x(mouse_pos.x - offset.x);
                }
                dragging = true;
                set_widget_as_selected_in_parent();
                return false;
            }
            return true;
        }

        if(event.type == mgl::Event::MouseButtonReleased && event.mouse_button.button == mgl::Mouse::Left) {
            if(dragging) {
                dragging = false;
                remove_widget_as_selected_in_parent();
                return false;
            }
            return true;
        }

        if(event.type == mgl::Event::MouseMoved && dragging) {
            set_value_from_x((float)event.mouse_move.x - offset.x);
            return false;
        }

        if(event.type == mgl::Event::MouseWheelScrolled) {
            const mgl::vec2f mouse_pos = window.get_mouse_position().to_vec2f();
            if(hit.contains(mouse_pos)) {
                set_value(value + (int)event.mouse_wheel_scroll.delta * 5);
                return false;
            }
        }

        if(event.type == mgl::Event::KeyPressed) {
            const mgl::vec2f mouse_pos = window.get_mouse_position().to_vec2f();
            if(!hit.contains(mouse_pos) || has_parent_with_selected_child_widget())
                return true;
            switch(event.key.code) {
                case mgl::Keyboard::Left:
                case mgl::Keyboard::Down:
                    set_value(value - 5);
                    return false;
                case mgl::Keyboard::Right:
                case mgl::Keyboard::Up:
                    set_value(value + 5);
                    return false;
                case mgl::Keyboard::Home:
                    set_value(min_val);
                    return false;
                case mgl::Keyboard::End:
                    set_value(max_val);
                    return false;
                default:
                    break;
            }
        }

        return true;
    }

    void Slider::draw_obs_meter(mgl::Window &window, mgl::vec2f bar_pos, mgl::vec2f bar_sz, const AudioMeterLevel &level) {
        const float ch_h = 3.0f;
        const float gap = 1.0f;

        const float l_val = std::min(1.0f, std::max(0.0f, level.left));
        const float r_val = std::min(1.0f, std::max(0.0f, level.right));
        const float p_l = std::min(1.0f, std::max(0.0f, level.peak_left));
        const float p_r = std::min(1.0f, std::max(0.0f, level.peak_right));

        for(int ch = 0; ch < 2; ++ch) {
            const float y = bar_pos.y + ch * (ch_h + gap);
            const float val = (ch == 0) ? l_val : r_val;
            const float peak = (ch == 0) ? p_l : p_r;

            // Track background
            mgl::Rectangle track_rect({bar_sz.x, ch_h});
            track_rect.set_position({bar_pos.x, y});
            track_rect.set_color(mgl::Color(14, 16, 20));
            window.draw(track_rect);

            // Active bar
            const float green_limit = 0.70f;  // ~ -20 dB
            const float yellow_limit = 0.88f; // ~ -9 dB

            // Green section [0.0 .. min(val, 0.70)]
            if(val > 0.001f) {
                const float g_w = bar_sz.x * std::min(val, green_limit);
                mgl::Rectangle g_rect({g_w, ch_h});
                g_rect.set_position({bar_pos.x, y});
                g_rect.set_color(mgl::Color(46, 204, 113));
                window.draw(g_rect);
            }

            // Yellow section [0.70 .. min(val, 0.88)]
            if(val > green_limit) {
                const float y_x = bar_pos.x + bar_sz.x * green_limit;
                const float y_w = bar_sz.x * (std::min(val, yellow_limit) - green_limit);
                mgl::Rectangle y_rect({y_w, ch_h});
                y_rect.set_position({y_x, y});
                y_rect.set_color(mgl::Color(241, 196, 15));
                window.draw(y_rect);
            }

            // Red section [0.88 .. val]
            if(val > yellow_limit) {
                const float r_x = bar_pos.x + bar_sz.x * yellow_limit;
                const float r_w = bar_sz.x * (val - yellow_limit);
                mgl::Rectangle r_rect({r_w, ch_h});
                r_rect.set_position({r_x, y});
                r_rect.set_color(mgl::Color(231, 76, 60));
                window.draw(r_rect);
            }

            // Peak hold line (white tick)
            if(peak > 0.01f) {
                const float pk_x = bar_pos.x + bar_sz.x * peak - 1.0f;
                mgl::Rectangle pk_rect({1.5f, ch_h});
                pk_rect.set_position({pk_x, y});
                pk_rect.set_color(mgl::Color(255, 255, 255));
                window.draw(pk_rect);
            }

            // Subtle scale tick marks at -20 dB and -9 dB
            mgl::Rectangle tick20({1.0f, ch_h});
            tick20.set_position({bar_pos.x + bar_sz.x * green_limit, y});
            tick20.set_color(mgl::Color(60, 60, 65));
            window.draw(tick20);

            mgl::Rectangle tick9({1.0f, ch_h});
            tick9.set_position({bar_pos.x + bar_sz.x * yellow_limit, y});
            tick9.set_color(mgl::Color(60, 60, 65));
            window.draw(tick9);
        }
    }

    void Slider::draw(mgl::Window &window, mgl::vec2f offset) {
        if(!visible)
            return;

        const mgl::vec2f draw_pos = (position + offset).floor();
        const mgl::vec2f size = get_size().floor();
        const mgl::vec2f bar = bar_size();
        const float bar_y = draw_pos.y + 4.0f;

        const bool hover = mgl::FloatRect(draw_pos, size).contains(window.get_mouse_position().to_vec2f()) && !has_parent_with_selected_child_widget();

        // Track.
        mgl::Rectangle track(bar);
        track.set_position({draw_pos.x, bar_y});
        track.set_color(mgl::Color(0, 0, 0, 140));
        window.draw(track);

        // Fill.
        const float frac = (max_val > min_val) ? (float)(value - min_val) / (float)(max_val - min_val) : 0.0f;
        if(frac > 0.001f) {
            mgl::Rectangle fill({bar.x * frac, bar.y});
            fill.set_position({draw_pos.x, bar_y});
            fill.set_color(get_color_theme().tint_color);
            window.draw(fill);
        }

        // Knob.
        const float knob_w = std::max(6.0f, 0.010f * get_theme().window_height);
        const float knob_h = bar.y + 6.0f;
        const float knob_x = draw_pos.x + bar.x * frac - knob_w * 0.5f;
        mgl::Rectangle knob({knob_w, knob_h});
        knob.set_position({knob_x, bar_y - 3.0f});
        knob.set_color(dragging ? get_color_theme().tint_color : mgl::Color(255, 255, 255));
        window.draw(knob);

        // Numeric readout with % sign
        value_text.set_string(std::to_string(value) + "%");
        const float gap = 0.006f * get_theme().window_height;
        value_text.set_position({(draw_pos.x + bar.x + gap), (bar_y - 2.0f)});
        value_text.set_color(get_color_theme().text_color);
        window.draw(value_text);

        // Integrated OBS Stereo VU Meter
        if(meter_enabled) {
            AudioMeterLevel level = AudioMeterManager::get_instance().get_levels(meter_source, (float)value / 100.0f, meter_device_id);
            draw_obs_meter(window, {draw_pos.x, bar_y + bar.y + 3.0f}, bar, level);
        }

        if(hover || dragging) {
            draw_rectangle_outline(window, {draw_pos.x, bar_y}, bar, get_color_theme().tint_color, 1.0f);
        }
    }
}
