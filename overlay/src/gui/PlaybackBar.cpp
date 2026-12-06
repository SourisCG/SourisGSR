#include "../../include/gui/PlaybackBar.hpp"
#include "../../include/gui/MediaControls.hpp"
#include "../../include/gui/VolumeControl.hpp"
#include "../../include/gui/VideoSectionsTimeline.hpp"
#include "../../include/gui/Widget.hpp"
#include "../../include/gui/Utils.hpp"
#include "../../include/Theme.hpp"

#include <mglpp/window/Window.hpp>

#include <algorithm>
#include <stdio.h>

namespace gsr {
    static const float track_height_scale = 0.03f;
    static const float section_controls_spacing_scale = 0.015f;
    static const mgl::Color background_color(55, 55, 55, 210);

    static void format_time(double seconds, char *buffer, size_t buffer_size) {
        const int total_seconds = std::max(0, (int)seconds);
        const int hours = total_seconds / 3600;
        const int minutes = (total_seconds / 60) % 60;
        const int remaining_seconds = total_seconds % 60;

        if(hours > 0)
            snprintf(buffer, buffer_size, "%d:%02d:%02d", hours, minutes, remaining_seconds);
        else
            snprintf(buffer, buffer_size, "%d:%02d", minutes, remaining_seconds);
    }

    static void format_progress(double position_seconds, double duration_seconds, char *buffer, size_t buffer_size) {
        char position_str[32];
        format_time(position_seconds, position_str, sizeof(position_str));
        if(duration_seconds <= 0.0) {
            snprintf(buffer, buffer_size, "%s", position_str);
            return;
        }

        char duration_str[32];
        format_time(duration_seconds, duration_str, sizeof(duration_str));
        snprintf(buffer, buffer_size, "%s / %s", position_str, duration_str);
    }

    PlaybackBar::PlaybackBar() : time_text("0:00", get_theme().body_font_desc.c_str()), controls_height(get_media_controls_height()) {
        time_text.set_color(get_color_theme().text_color);
    }

    void PlaybackBar::draw(mgl::Window &window, mgl::FloatRect area, const State &state, const Controls &controls, mgl::vec2f mouse_pos) {
        update_time_text(state.position_seconds, state.duration_seconds);
        const Layout layout = get_layout(area);

        draw_rectangle(window, layout.background.position, layout.background.size, background_color);
        controls.timeline.draw(window, layout.track);

        time_text.set_position(layout.text_position);
        window.draw(time_text);
        controls.section_controls.draw(window, get_section_controls_position(layout, controls.section_controls.get_size()));

        mgl::Texture *play_pause_texture = state.paused ? &get_theme().play_texture : &get_theme().pause_texture;
        mgl::Texture *fullscreen_texture = state.fullscreen ? &get_theme().fullscreen_exit_texture : &get_theme().fullscreen_texture;
        draw_media_button(window, layout.play_pause_button, play_pause_texture, layout.play_pause_button.contains(mouse_pos));
        draw_media_button(window, layout.fullscreen_button, fullscreen_texture, layout.fullscreen_button.contains(mouse_pos));
        controls.volume.draw(window, layout.volume, mouse_pos);
    }

    bool PlaybackBar::contains(mgl::FloatRect area, mgl::vec2f point) const {
        return get_layout(area).background.contains(point);
    }

    PlaybackBar::Control PlaybackBar::get_control_at(mgl::FloatRect area, const VolumeControl &volume_control, mgl::vec2f point) const {
        const Layout layout = get_layout(area);
        if(!layout.background.contains(point))
            return Control::NONE;

        if(layout.play_pause_button.contains(point))
            return Control::PLAY_PAUSE;

        if(layout.fullscreen_button.contains(point))
            return Control::FULLSCREEN;

        if(volume_control.contains(layout.volume, point))
            return Control::VOLUME;

        return is_in_media_track_area(layout.track, layout.track_area, point) ? Control::SEEK : Control::NONE;
    }

    mgl::FloatRect PlaybackBar::get_track_rect(mgl::FloatRect area) const {
        return get_layout(area).track;
    }

    mgl::FloatRect PlaybackBar::get_volume_rect(mgl::FloatRect area) const {
        return get_layout(area).volume;
    }

    mgl::vec2f PlaybackBar::get_section_controls_position(const Layout &layout, mgl::vec2f section_controls_size) const {
        const mgl::FloatRect &controls_row = layout.play_pause_button;
        return mgl::vec2f(
            layout.text_position.x + reserved_text_width + section_controls_spacing_scale * get_theme().window_height,
            controls_row.position.y + (controls_row.size.y - section_controls_size.y) * 0.5f).floor();
    }

    PlaybackBar::Layout PlaybackBar::get_layout(mgl::FloatRect area) const {
        const float padding = get_media_controls_padding();
        const float track_height = (int)(track_height_scale * get_theme().window_height);
        const float background_height = padding + track_height + controls_height;
        const mgl::vec2f button_size(controls_height, controls_height);

        Layout layout;
        layout.background = mgl::FloatRect(
            mgl::vec2f(area.position.x, area.position.y + area.size.y - background_height).floor(),
            mgl::vec2f(area.size.x, background_height).floor());
        layout.track_area = mgl::FloatRect(layout.background.position, mgl::vec2f(layout.background.size.x, padding + track_height));
        layout.track = mgl::FloatRect(
            layout.background.position + mgl::vec2f(padding, padding),
            mgl::vec2f(std::max(0.0f, layout.background.size.x - padding * 2.0f), track_height));

        const float controls_y = layout.track_area.position.y + layout.track_area.size.y;
        const float background_end_x = layout.background.position.x + layout.background.size.x;
        const float volume_width = VolumeControl::get_width(controls_height);
        layout.play_pause_button = mgl::FloatRect(mgl::vec2f(layout.background.position.x, controls_y), button_size);
        layout.text_position = mgl::vec2f(layout.play_pause_button.position.x + button_size.x + padding, controls_y + padding).floor();
        layout.fullscreen_button = mgl::FloatRect(mgl::vec2f(background_end_x - button_size.x, controls_y), button_size);
        layout.volume = mgl::FloatRect(
            mgl::vec2f(layout.fullscreen_button.position.x - padding - volume_width, controls_y),
            mgl::vec2f(volume_width, controls_height));
        return layout;
    }

    void PlaybackBar::update_time_text(double position_seconds, double duration_seconds) {
        char text[80];
        if(duration_seconds != reserved_text_duration_seconds) {
            reserved_text_duration_seconds = duration_seconds;
            format_progress(duration_seconds, duration_seconds, text, sizeof(text));
            reserved_text_width = mgl::Text(text, get_theme().body_font_desc.c_str()).get_bounds().size.x;
        }

        format_progress(position_seconds, duration_seconds, text, sizeof(text));
        if(time_text.get_string() != text)
            time_text.set_string(text);
    }
}
