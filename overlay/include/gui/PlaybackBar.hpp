#pragma once

#include <mglpp/graphics/Text.hpp>
#include <mglpp/system/FloatRect.hpp>

namespace mgl {
    class Window;
    class Texture;
}

namespace gsr {
    class VolumeControl;
    class VideoSectionsTimeline;
    class Widget;

    class PlaybackBar {
    public:
        enum class Control {
            NONE,
            PLAY_PAUSE,
            SEEK,
            VOLUME,
            FULLSCREEN
        };

        struct State {
            double position_seconds = 0.0;
            double duration_seconds = 0.0;
            bool paused = false;
            bool fullscreen = false;
        };

        struct Controls {
            const VolumeControl &volume;
            const VideoSectionsTimeline &timeline;
            Widget &section_controls;
        };

        PlaybackBar();
        PlaybackBar(const PlaybackBar&) = delete;
        PlaybackBar& operator=(const PlaybackBar&) = delete;

        void draw(mgl::Window &window, mgl::FloatRect area, const State &state, const Controls &controls, mgl::vec2f mouse_pos);
        bool contains(mgl::FloatRect area, mgl::vec2f point) const;
        Control get_control_at(mgl::FloatRect area, const VolumeControl &volume_control, mgl::vec2f point) const;
        mgl::FloatRect get_track_rect(mgl::FloatRect area) const;
        mgl::FloatRect get_volume_rect(mgl::FloatRect area) const;
    private:
        struct Layout {
            mgl::FloatRect background;
            mgl::FloatRect track_area;
            mgl::FloatRect track;
            mgl::FloatRect play_pause_button;
            mgl::vec2f text_position;
            mgl::FloatRect volume;
            mgl::FloatRect fullscreen_button;
        };

        Layout get_layout(mgl::FloatRect area) const;
        mgl::vec2f get_section_controls_position(const Layout &layout, mgl::vec2f section_controls_size) const;
        void update_time_text(double position_seconds, double duration_seconds);
    private:
        mgl::Text time_text;
        float controls_height = 0.0f;
        float reserved_text_width = 0.0f;
        double reserved_text_duration_seconds = -1.0;
    };
}
