#include "../../include/gui/VideoPlayerView.hpp"
#include "../../include/gui/Utils.hpp"
#include "../../include/gui/Button.hpp"
#include "../../include/gui/CheckBox.hpp"
#include "../../include/Theme.hpp"
#include "../../include/Translation.hpp"

#include <mglpp/graphics/Sprite.hpp>
#include <mglpp/graphics/Rectangle.hpp>
#include <mglpp/window/Event.hpp>
#include <mglpp/window/Window.hpp>

#include <algorithm>
#include <cmath>
#include <stdio.h>

namespace gsr {
    static const double scrub_seek_cooldown_seconds = 0.1;
    static const double scrub_fast_seek_min_video_seconds_per_second = 4.0;
    static const double scrub_settle_seconds = 0.15;
    static const double fullscreen_controls_hide_timeout_seconds = 2.0;

    static bool covers_area(mgl::FloatRect video_rect, mgl::FloatRect area) {
        return video_rect.size.x >= std::floor(area.size.x) && video_rect.size.y >= std::floor(area.size.y);
    }

    static mgl::FloatRect fit_video_rect(mgl::vec2i video_size, mgl::FloatRect area) {
        const mgl::vec2f fitted_size = scale_keep_aspect_ratio(video_size.to_vec2f(), area.size).floor();
        return mgl::FloatRect((area.position + (area.size - fitted_size) * 0.5f).floor(), fitted_size);
    }

    VideoPlayerView::VideoPlayerView(VideoPlayerContext context) :
        video_player(std::move(context)),
        section_controls(List::Orientation::HORIZONTAL, List::Alignment::CENTER),
        error_text("", get_theme().body_font_desc.c_str())
    {
        error_text.set_color(mgl::Color(255, 100, 100));
        video_player.on_play_started = [this]() {
            handle_play_started();
        };
        video_player.on_audio_tracks_received = [this](std::vector<PlayerAudioTrack> tracks) {
            handle_audio_tracks_received(std::move(tracks));
        };
        video_player.on_sections_size_received = [this](int64_t size_bytes) {
            handle_sections_size_received(size_bytes);
        };
        video_player.on_error = [this](const std::string &error) {
            show_error(error);
        };
        volume_control.on_changed = [this](double) {
            changed_settings.volume = true;
        };
        sections_timeline.on_scrub_start = [this](double fraction) {
            start_scrubbing(fraction);
        };
        sections_timeline.on_scrub = [this](double fraction) {
            update_scrubbing(fraction);
        };
        sections_timeline.on_scrub_end = [this]() {
            stop_scrubbing();
        };
        sections_timeline.on_changed = [this]() {
            update_play_ranges();
            request_sections_size();
        };
        create_section_controls();
    }

    void VideoPlayerView::create_section_controls() {
        auto only_play_sections_checkbox = std::make_unique<CheckBox>(get_theme().body_font_desc.c_str(), TR("Only play sections"));
        only_play_sections_checkbox->on_changed = [this](bool) {
            update_play_ranges();
        };
        this->only_play_sections_checkbox = only_play_sections_checkbox.get();
        section_controls.add_widget(std::move(only_play_sections_checkbox));

        add_section_button(TR("Insert section"), [this]() { sections_timeline.insert_section_at_playback_position(); });
        add_section_button(TR("Set start"), [this]() { sections_timeline.set_section_start_at_playback_position(); });
        add_section_button(TR("Set end"), [this]() { sections_timeline.set_section_end_at_playback_position(); });
        add_section_button(TR("Remove section"), [this]() { sections_timeline.remove_section_at_playback_position(); });
        add_section_button(TR("Remove all sections"), [this]() { sections_timeline.remove_all_sections(); });
    }

    void VideoPlayerView::add_section_button(const char *text, std::function<void()> on_click) {
        auto button = std::make_unique<Button>(get_theme().body_font_desc.c_str(), text, mgl::vec2f(0.0f, 0.0f), mgl::Color(0, 0, 0, 120));
        button->on_click = std::move(on_click);
        section_controls.add_widget(std::move(button));
    }

    void VideoPlayerView::play(const std::string &filepath, double start_position_seconds) {
        std::string error;
        if(!video_player.start(error)) {
            show_error(error);
            return;
        }

        video_player.play(filepath, start_position_seconds);
        video_player.request_audio_tracks();
    }

    void VideoPlayerView::handle_play_started() {
        error_text.set_string("");
        changed_settings = ChangedSettings();
        request_sections_size();
    }

    void VideoPlayerView::request_sections_size() {
        const std::vector<VideoSection> &sections = sections_timeline.get_sections();
        if(sections.empty()) {
            if(on_sections_size_changed)
                on_sections_size_changed(std::nullopt);
            return;
        }

        if(video_player.is_playing())
            video_player.request_sections_size(sections);
    }

    void VideoPlayerView::handle_sections_size_received(int64_t size_bytes) {
        if(on_sections_size_changed && !sections_timeline.get_sections().empty())
            on_sections_size_changed(size_bytes);
    }

    void VideoPlayerView::handle_audio_tracks_received(std::vector<PlayerAudioTrack> tracks) {
        audio_tracks.tracks = std::move(tracks);
        audio_tracks.enabled.resize(audio_tracks.tracks.size(), true);
        audio_tracks.volumes.resize(audio_tracks.tracks.size(), 1.0);
        changed_settings.audio_tracks = true;
        changed_settings.audio_track_volumes = true;
        if(on_audio_tracks_loaded)
            on_audio_tracks_loaded();
    }

    void VideoPlayerView::update() {
        video_player.process_events();
        send_changed_settings();
        send_pending_scrub_seek_when_ready();
        send_exact_seek_when_scrub_settles();

        const PlaybackProgress progress = get_playback_progress();
        sections_timeline.set_playback_progress(progress.position_seconds, progress.duration_seconds);
    }

    void VideoPlayerView::send_changed_settings() {
        if(!video_player.is_playing())
            return;

        if(changed_settings.volume)
            video_player.set_volume(volume_control.get_volume());
        if(changed_settings.play_ranges)
            video_player.set_play_ranges(play_ranges);

        if(!audio_tracks.tracks.empty()) {
            if(changed_settings.audio_tracks)
                video_player.set_audio_tracks(audio_tracks.enabled);
            if(changed_settings.audio_track_volumes)
                video_player.set_audio_track_volumes(audio_tracks.volumes);
        }

        changed_settings = { false, false, false, false };
    }

    bool VideoPlayerView::on_event(mgl::Event &event, mgl::Window &window, mgl::FloatRect area) {
        if(event.type == mgl::Event::KeyPressed || event.type == mgl::Event::KeyReleased)
            return handle_key_event(event);

        if(event.type == mgl::Event::MouseMoved) {
            mouse_moved_clock.restart();
            const mgl::vec2f mouse_pos(event.mouse_move.x, event.mouse_move.y);
            if(volume_control.is_dragging()) {
                handle_volume_dragging(area, mouse_pos);
                return false;
            }

            if(!sections_timeline.is_dragging())
                return true;

            handle_timeline_dragging(area, mouse_pos);
            return false;
        }

        if(event.type == mgl::Event::MouseButtonPressed && event.mouse_button.button == mgl::Mouse::Left) {
            const mgl::vec2f mouse_pos(event.mouse_button.x, event.mouse_button.y);
            if(!area.contains(mouse_pos))
                return true;

            mouse_moved_clock.restart();
            if(!sections_timeline.is_dragging())
                handle_mouse_pressed(event, window, area, mouse_pos);
            return false;
        }

        if(event.type == mgl::Event::MouseButtonPressed && event.mouse_button.button == mgl::Mouse::Right) {
            const mgl::vec2f mouse_pos(event.mouse_button.x, event.mouse_button.y);
            if(!area.contains(mouse_pos))
                return true;

            mouse_moved_clock.restart();
            const bool in_track = playback_bar.get_control_at(area, volume_control, mouse_pos) == PlaybackBar::Control::SEEK;
            if(video_player.get_video_texture() && !sections_timeline.is_dragging() && in_track
                && sections_timeline.start_section_creation_drag(playback_bar.get_track_rect(area), mouse_pos))
            {
                timeline_drag_button = mgl::Mouse::Right;
            }
            return false;
        }

        if(event.type == mgl::Event::MouseButtonReleased && event.mouse_button.button == mgl::Mouse::Right) {
            if(!sections_timeline.is_dragging() || timeline_drag_button != mgl::Mouse::Right)
                return true;

            sections_timeline.stop_drag();
            return false;
        }

        if(event.type == mgl::Event::MouseButtonReleased && event.mouse_button.button == mgl::Mouse::Left) {
            if(volume_control.is_dragging()) {
                volume_control.on_mouse_released();
                return false;
            }

            if(!sections_timeline.is_dragging() || timeline_drag_button != mgl::Mouse::Left)
                return true;

            sections_timeline.stop_drag();
            return false;
        }

        return true;
    }

    bool VideoPlayerView::handle_key_event(const mgl::Event &event) {
        if(!fullscreen || event.key.code != mgl::Keyboard::Escape)
            return true;

        if(event.type == mgl::Event::KeyReleased)
            fullscreen = false;
        return false;
    }

    void VideoPlayerView::handle_mouse_pressed(mgl::Event &event, mgl::Window &window, mgl::FloatRect area, mgl::vec2f mouse_pos) {
        if(!video_player.get_video_texture())
            return;

        if(playback_bar.contains(area, mouse_pos) && !section_controls.on_event(event, window, mgl::vec2f(0.0f, 0.0f)))
            return;

        switch(playback_bar.get_control_at(area, volume_control, mouse_pos)) {
            case PlaybackBar::Control::PLAY_PAUSE:
                toggle_pause();
                break;
            case PlaybackBar::Control::FULLSCREEN:
                toggle_fullscreen();
                break;
            case PlaybackBar::Control::SEEK:
                if(sections_timeline.start_drag(playback_bar.get_track_rect(area), mouse_pos))
                    timeline_drag_button = mgl::Mouse::Left;
                break;
            case PlaybackBar::Control::VOLUME:
                volume_control.on_mouse_pressed(playback_bar.get_volume_rect(area), mouse_pos);
                break;
            case PlaybackBar::Control::NONE:
                if(!playback_bar.contains(area, mouse_pos))
                    toggle_pause();
                break;
        }
    }

    void VideoPlayerView::handle_timeline_dragging(mgl::FloatRect area, mgl::vec2f mouse_pos) {
        sections_timeline.update_drag(playback_bar.get_track_rect(area), mouse_pos.x);
    }

    void VideoPlayerView::handle_volume_dragging(mgl::FloatRect area, mgl::vec2f mouse_pos) {
        volume_control.on_mouse_moved(playback_bar.get_volume_rect(area), mouse_pos.x);
    }

    void VideoPlayerView::set_volume(double volume) {
        volume_control.set_volume(volume);
        changed_settings.volume = true;
    }

    double VideoPlayerView::get_volume() const {
        return volume_control.get_volume();
    }

    void VideoPlayerView::set_only_play_sections(bool only_play_sections) {
        only_play_sections_checkbox->set_checked(only_play_sections);
    }

    bool VideoPlayerView::is_only_play_sections() const {
        return only_play_sections_checkbox->is_checked();
    }

    void VideoPlayerView::update_play_ranges() {
        play_ranges = only_play_sections_checkbox->is_checked() ? sections_timeline.get_sections() : std::vector<VideoSection>();
        changed_settings.play_ranges = true;
    }

    VideoSectionsTimeline& VideoPlayerView::get_sections_timeline() {
        return sections_timeline;
    }

    const std::vector<PlayerAudioTrack>& VideoPlayerView::get_audio_tracks() const {
        return audio_tracks.tracks;
    }

    const std::vector<bool>& VideoPlayerView::get_audio_tracks_enabled() const {
        return audio_tracks.enabled;
    }

    void VideoPlayerView::set_audio_tracks_enabled(std::vector<bool> enabled) {
        audio_tracks.enabled = std::move(enabled);
        if(!audio_tracks.tracks.empty())
            audio_tracks.enabled.resize(audio_tracks.tracks.size(), true);
        changed_settings.audio_tracks = true;
    }

    void VideoPlayerView::set_audio_track_enabled(size_t track_index, bool enabled) {
        if(track_index >= audio_tracks.enabled.size())
            return;

        audio_tracks.enabled[track_index] = enabled;
        changed_settings.audio_tracks = true;
    }

    const std::vector<double>& VideoPlayerView::get_audio_track_volumes() const {
        return audio_tracks.volumes;
    }

    void VideoPlayerView::set_audio_track_volumes(std::vector<double> volumes) {
        audio_tracks.volumes = std::move(volumes);
        if(!audio_tracks.tracks.empty())
            audio_tracks.volumes.resize(audio_tracks.tracks.size(), 1.0);
        changed_settings.audio_track_volumes = true;
    }

    void VideoPlayerView::set_audio_track_volume(size_t track_index, double volume) {
        if(track_index >= audio_tracks.volumes.size())
            return;

        audio_tracks.volumes[track_index] = std::clamp(volume, 0.0, 1.0);
        changed_settings.audio_track_volumes = true;
    }

    void VideoPlayerView::draw(mgl::Window &window, mgl::FloatRect area) {
        const std::optional<mgl::FloatRect> video_rect = get_video_rect(area);
        if(!video_rect || !covers_area(*video_rect, area))
            draw_background(window, area);

        if(video_rect) {
            draw_video(window, *video_rect);

            const mgl::vec2f mouse_pos = window.get_mouse_position().to_vec2f();
            if(are_controls_visible(area, mouse_pos)) {
                const PlaybackProgress progress = get_playback_progress();
                const PlaybackBar::State state = { progress.position_seconds, progress.duration_seconds, progress.paused, fullscreen };
                playback_bar.draw(window, area, state, { volume_control, sections_timeline, section_controls }, mouse_pos);
            }
        }

        draw_error(window, area);
    }

    void VideoPlayerView::draw_background(mgl::Window &window, mgl::FloatRect area) {
        if(!fullscreen) {
            draw_rectangle(window, area.position, area.size, mgl::Color(0, 0, 0, 255));
            return;
        }

        mgl::Rectangle background(area.position, area.size);
        background.set_color(mgl::Color(0, 0, 0, 255));
        window.draw(background);
    }

    void VideoPlayerView::draw_video(mgl::Window &window, mgl::FloatRect video_rect) {
        mgl::Texture *video_texture = video_player.get_video_texture();
        if(!fullscreen) {
            draw_texture(window, video_texture, video_rect.position, video_rect.size);
            return;
        }

        mgl::Sprite video_sprite(video_texture);
        video_sprite.set_size(video_rect.size);
        video_sprite.set_position(video_rect.position);
        window.draw(video_sprite);
    }

    void VideoPlayerView::draw_error(mgl::Window &window, mgl::FloatRect area) {
        if(error_text.get_string().empty())
            return;

        error_text.set_wrap_width((int)area.size.x);
        error_text.set_position((area.position + (area.size - error_text.get_bounds().size) * 0.5f).floor());
        window.draw(error_text);
    }

    std::optional<mgl::FloatRect> VideoPlayerView::get_video_rect(mgl::FloatRect area) {
        mgl::Texture *video_texture = video_player.get_video_texture();
        if(!video_texture)
            return std::nullopt;
        return fit_video_rect(video_texture->get_size(), area);
    }

    bool VideoPlayerView::are_controls_visible(mgl::FloatRect area, mgl::vec2f mouse_pos) {
        return !fullscreen
            || scrubbing.active
            || volume_control.is_dragging()
            || playback_bar.contains(area, mouse_pos)
            || mouse_moved_clock.get_elapsed_time_seconds() < fullscreen_controls_hide_timeout_seconds;
    }

    PlaybackProgress VideoPlayerView::get_playback_progress() const {
        PlaybackProgress progress = video_player.get_playback_progress();
        if(scrubbing.active) {
            progress.position_seconds = scrubbing.fraction * progress.duration_seconds;
            progress.paused = !scrubbing.resume_on_release;
        }
        return progress;
    }

    bool VideoPlayerView::is_fullscreen() const {
        return fullscreen;
    }

    void VideoPlayerView::toggle_fullscreen() {
        fullscreen = !fullscreen;
    }

    void VideoPlayerView::start_scrubbing(double fraction) {
        scrubbing.active = true;
        scrubbing.fraction = fraction;
        scrubbing.resume_on_release = !video_player.get_playback_progress().paused;
        if(scrubbing.resume_on_release)
            video_player.set_paused(true);
        send_scrub_seek(SeekMode::EXACT);
    }

    void VideoPlayerView::update_scrubbing(double fraction) {
        if(!scrubbing.active || fraction == scrubbing.fraction)
            return;

        scrubbing.fraction = fraction;
        scrubbing.seek_pending = true;
        scrubbing.moved_clock.restart();
        send_pending_scrub_seek_when_ready();
    }

    void VideoPlayerView::stop_scrubbing() {
        if(!scrubbing.active)
            return;

        if(scrubbing.seek_pending || scrubbing.exact_seek_needed)
            send_scrub_seek(SeekMode::EXACT);
        finish_scrubbing();
    }

    void VideoPlayerView::finish_scrubbing() {
        scrubbing.active = false;
        if(scrubbing.resume_on_release)
            video_player.set_paused(false);
    }

    void VideoPlayerView::send_pending_scrub_seek_when_ready() {
        if(scrubbing.seek_pending && !video_player.is_seeking() && scrubbing.seek_cooldown_clock.get_elapsed_time_seconds() >= scrub_seek_cooldown_seconds)
            send_scrub_seek(get_scrub_seek_mode());
    }

    void VideoPlayerView::send_exact_seek_when_scrub_settles() {
        if(scrubbing.active && scrubbing.exact_seek_needed && !scrubbing.seek_pending && !video_player.is_seeking() && scrubbing.moved_clock.get_elapsed_time_seconds() >= scrub_settle_seconds)
            send_scrub_seek(SeekMode::EXACT);
    }

    SeekMode VideoPlayerView::get_scrub_seek_mode() {
        const double moved_video_seconds = std::abs(scrubbing.fraction - scrubbing.sent_fraction) * video_player.get_playback_progress().duration_seconds;
        const double elapsed_seconds = std::max(scrubbing.seek_cooldown_clock.get_elapsed_time_seconds(), scrub_seek_cooldown_seconds);
        return moved_video_seconds / elapsed_seconds >= scrub_fast_seek_min_video_seconds_per_second ? SeekMode::FAST : SeekMode::EXACT;
    }

    void VideoPlayerView::send_scrub_seek(SeekMode mode) {
        scrubbing.seek_pending = false;
        scrubbing.exact_seek_needed = mode == SeekMode::FAST;
        scrubbing.sent_fraction = scrubbing.fraction;
        scrubbing.seek_cooldown_clock.restart();
        video_player.seek(scrubbing.fraction * video_player.get_playback_progress().duration_seconds, mode);
    }

    void VideoPlayerView::toggle_pause() {
        if(scrubbing.active)
            scrubbing.resume_on_release = !scrubbing.resume_on_release;
        else
            video_player.set_paused(!video_player.get_playback_progress().paused);
    }

    void VideoPlayerView::pause() {
        if(scrubbing.active)
            scrubbing.resume_on_release = false;
        else if(video_player.is_playing() && !video_player.get_playback_progress().paused)
            video_player.set_paused(true);
    }

    void VideoPlayerView::seek_relative(double seconds, SeekMode mode) {
        if(!scrubbing.active && video_player.is_playing())
            video_player.seek_relative(seconds, mode);
    }

    void VideoPlayerView::step_frames(int num_frames) {
        if(!scrubbing.active && video_player.is_playing())
            video_player.step_frames(num_frames);
    }

    void VideoPlayerView::show_error(const std::string &error) {
        fprintf(stderr, "gsr-ui error: video player: %s\n", error.c_str());
        error_text.set_string(std::string(TR("Failed to play the video")) + ": " + error);
    }
}
