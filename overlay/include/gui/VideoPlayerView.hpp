#pragma once

#include "PlaybackBar.hpp"
#include "VolumeControl.hpp"
#include "VideoSectionsTimeline.hpp"
#include "List.hpp"
#include "../VideoPlayerProcess.hpp"

#include <mglpp/graphics/Text.hpp>
#include <mglpp/window/Mouse.hpp>
#include <mglpp/system/Clock.hpp>
#include <mglpp/system/FloatRect.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace mgl {
    class Event;
    class Window;
}

namespace gsr {
    class CheckBox;

    class VideoPlayerView {
    public:
        VideoPlayerView(VideoPlayerContext context);
        VideoPlayerView(const VideoPlayerView&) = delete;
        VideoPlayerView& operator=(const VideoPlayerView&) = delete;

        void play(const std::string &filepath, double start_position_seconds);
        void update();
        bool on_event(mgl::Event &event, mgl::Window &window, mgl::FloatRect area);
        void draw(mgl::Window &window, mgl::FloatRect area);

        PlaybackProgress get_playback_progress() const;
        bool is_fullscreen() const;
        void toggle_fullscreen();
        void toggle_pause();
        void pause();
        void seek_relative(double seconds, SeekMode mode);
        void step_frames(int num_frames);

        void set_volume(double volume);
        double get_volume() const;
        void set_only_play_sections(bool only_play_sections);
        bool is_only_play_sections() const;
        VideoSectionsTimeline& get_sections_timeline();

        const std::vector<PlayerAudioTrack>& get_audio_tracks() const;
        const std::vector<bool>& get_audio_tracks_enabled() const;
        void set_audio_tracks_enabled(std::vector<bool> enabled);
        void set_audio_track_enabled(size_t track_index, bool enabled);
        const std::vector<double>& get_audio_track_volumes() const;
        void set_audio_track_volumes(std::vector<double> volumes);
        void set_audio_track_volume(size_t track_index, double volume);

        std::function<void()> on_audio_tracks_loaded;
        std::function<void(std::optional<int64_t> size_bytes)> on_sections_size_changed;
    private:
        struct AudioTracks {
            std::vector<PlayerAudioTrack> tracks;
            std::vector<bool> enabled;
            std::vector<double> volumes;
        };

        struct ChangedSettings {
            bool volume = true;
            bool play_ranges = true;
            bool audio_tracks = true;
            bool audio_track_volumes = true;
        };

        struct Scrubbing {
            bool active = false;
            bool seek_pending = false;
            bool exact_seek_needed = false;
            bool resume_on_release = false;
            double fraction = 0.0;
            double sent_fraction = 0.0;
            mgl::Clock seek_cooldown_clock;
            mgl::Clock moved_clock;
        };

        std::optional<mgl::FloatRect> get_video_rect(mgl::FloatRect area);
        bool are_controls_visible(mgl::FloatRect area, mgl::vec2f mouse_pos);
        void create_section_controls();
        void add_section_button(const char *text, std::function<void()> on_click);
        bool handle_key_event(const mgl::Event &event);
        void handle_mouse_pressed(mgl::Event &event, mgl::Window &window, mgl::FloatRect area, mgl::vec2f mouse_pos);
        void update_play_ranges();
        void request_sections_size();
        void handle_sections_size_received(int64_t size_bytes);
        void handle_timeline_dragging(mgl::FloatRect area, mgl::vec2f mouse_pos);
        void handle_volume_dragging(mgl::FloatRect area, mgl::vec2f mouse_pos);
        void handle_play_started();
        void handle_audio_tracks_received(std::vector<PlayerAudioTrack> tracks);
        void send_changed_settings();

        void start_scrubbing(double fraction);
        void update_scrubbing(double fraction);
        void stop_scrubbing();
        void finish_scrubbing();
        void send_pending_scrub_seek_when_ready();
        void send_exact_seek_when_scrub_settles();
        SeekMode get_scrub_seek_mode();
        void send_scrub_seek(SeekMode mode);

        void show_error(const std::string &error);
        void draw_background(mgl::Window &window, mgl::FloatRect area);
        void draw_video(mgl::Window &window, mgl::FloatRect video_rect);
        void draw_error(mgl::Window &window, mgl::FloatRect area);
    private:
        VideoPlayerProcess video_player;
        PlaybackBar playback_bar;
        VideoSectionsTimeline sections_timeline;
        mgl::Mouse::Button timeline_drag_button = mgl::Mouse::Left;
        List section_controls;
        CheckBox *only_play_sections_checkbox = nullptr;
        Scrubbing scrubbing;
        VolumeControl volume_control;
        std::vector<VideoSection> play_ranges;
        AudioTracks audio_tracks;
        ChangedSettings changed_settings;
        mgl::Clock mouse_moved_clock;
        bool fullscreen = false;
        mgl::Text error_text;
    };
}
