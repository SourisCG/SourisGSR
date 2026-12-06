#include "../../include/gui/VideoSectionsTimeline.hpp"
#include "../../include/gui/MediaControls.hpp"
#include "../../include/gui/Utils.hpp"
#include "../../include/Theme.hpp"

#include <mglpp/window/Window.hpp>

#include <algorithm>
#include <cmath>

namespace gsr {
    static const double min_section_seconds = 0.1;
    static const float edge_handle_width_scale = 0.003f;
    static const float playhead_width_scale = 0.002f;
    static const uint8_t section_alpha = 110;
    static const uint8_t selected_section_alpha = 200;
    static const mgl::Color background_color(255, 255, 255, 60);
    static const mgl::Color playhead_color(255, 255, 255, 255);

    static float get_edge_handle_width() {
        return std::max(1.0f, std::floor(edge_handle_width_scale * get_theme().window_height));
    }

    void VideoSectionsTimeline::draw(mgl::Window &window, mgl::FloatRect rect) const {
        draw_rectangle(window, rect.position, rect.size, background_color);
        if(duration_seconds <= 0.0)
            return;

        const int replaced_section_index = is_section_drag() ? section_drag.replaced_section_index : -1;
        const int playback_section_index = get_section_index_at(position_seconds);
        for(size_t i = 0; i < sections.size(); ++i) {
            if((int)i != replaced_section_index)
                draw_section(window, rect, sections[i], (int)i == playback_section_index);
        }

        if(is_section_drag()) {
            const double from_seconds = std::min(section_drag.anchor_seconds, section_drag.position_seconds);
            const double to_seconds = std::max(section_drag.anchor_seconds, section_drag.position_seconds);
            draw_section(window, rect, {from_seconds, to_seconds}, true);
        }

        const float playhead_width = std::max(1.0f, std::floor(playhead_width_scale * get_theme().window_height));
        const float playhead_x = seconds_to_x(rect, position_seconds) - playhead_width * 0.5f;
        draw_rectangle(window, mgl::vec2f(playhead_x, rect.position.y).floor(), mgl::vec2f(playhead_width, rect.size.y), playhead_color);
    }

    void VideoSectionsTimeline::draw_section(mgl::Window &window, mgl::FloatRect rect, const VideoSection &section, bool selected) const {
        const float start_x = std::floor(seconds_to_x(rect, section.start_seconds));
        const float end_x = std::floor(seconds_to_x(rect, section.end_seconds));
        mgl::Color color = get_color_theme().tint_color;
        color.a = selected ? selected_section_alpha : section_alpha;
        draw_rectangle(window, mgl::vec2f(start_x, rect.position.y), mgl::vec2f(std::max(1.0f, end_x - start_x), rect.size.y), color);
        if(!selected)
            return;

        const float handle_width = get_edge_handle_width();
        draw_rectangle(window, mgl::vec2f(start_x, rect.position.y), mgl::vec2f(handle_width, rect.size.y), get_color_theme().text_color);
        draw_rectangle(window, mgl::vec2f(end_x - handle_width, rect.position.y), mgl::vec2f(handle_width, rect.size.y), get_color_theme().text_color);
    }

    void VideoSectionsTimeline::set_playback_progress(double position_seconds, double duration_seconds) {
        this->position_seconds = position_seconds;
        if(duration_seconds == this->duration_seconds)
            return;

        this->duration_seconds = duration_seconds;
        if(duration_seconds > 0.0)
            fit_sections_to_duration();
    }

    void VideoSectionsTimeline::fit_sections_to_duration() {
        bool changed = false;
        for(VideoSection &section : sections) {
            if(section.end_seconds > duration_seconds) {
                section.end_seconds = duration_seconds;
                changed = true;
            }
        }

        if(changed) {
            remove_short_sections();
            notify_changed();
        }
    }

    void VideoSectionsTimeline::remove_short_sections() {
        const size_t num_sections = sections.size();
        sections.erase(std::remove_if(sections.begin(), sections.end(), [](const VideoSection &section) {
            return section.end_seconds - section.start_seconds < min_section_seconds;
        }), sections.end());

        if(sections.size() != num_sections)
            stop_section_edge_drag();
    }

    void VideoSectionsTimeline::stop_section_edge_drag() {
        if(drag == DragType::SECTION_EDGE)
            drag = DragType::SEEK;
    }

    void VideoSectionsTimeline::insert_section_at_playback_position() {
        if(duration_seconds <= 0.0)
            return;

        stop_section_edge_drag();

        const double playback_seconds = std::clamp(position_seconds, 0.0, duration_seconds);
        const int index = get_section_index_at(playback_seconds);
        if(index == -1) {
            const Gap gap = get_free_gap_at(playback_seconds);
            add_section({playback_seconds, gap.end_seconds});
            return;
        }

        VideoSection &section = sections[index];
        if(playback_seconds - section.start_seconds < min_section_seconds || section.end_seconds - playback_seconds < min_section_seconds)
            return;

        const double end_seconds = section.end_seconds;
        section.end_seconds = playback_seconds;
        add_section({playback_seconds, end_seconds});
    }

    void VideoSectionsTimeline::set_section_start_at_playback_position() {
        if(duration_seconds <= 0.0)
            return;

        stop_section_edge_drag();

        const double playback_seconds = std::clamp(position_seconds, 0.0, duration_seconds);
        int index = get_section_index_at(playback_seconds);
        if(index == -1)
            index = get_first_section_after(playback_seconds);

        if(index == -1)
            return;

        VideoSection &section = sections[index];
        if(section.end_seconds - playback_seconds < min_section_seconds)
            return;

        section.start_seconds = playback_seconds;
        notify_changed();
    }

    void VideoSectionsTimeline::set_section_end_at_playback_position() {
        if(duration_seconds <= 0.0)
            return;

        stop_section_edge_drag();

        const double playback_seconds = std::clamp(position_seconds, 0.0, duration_seconds);
        int index = get_section_index_at(playback_seconds);
        if(index == -1)
            index = get_last_section_before(playback_seconds);

        if(index == -1)
            return;

        VideoSection &section = sections[index];
        if(playback_seconds - section.start_seconds < min_section_seconds)
            return;

        section.end_seconds = playback_seconds;
        notify_changed();
    }

    void VideoSectionsTimeline::remove_section_at_playback_position() {
        stop_section_edge_drag();
        const int index = get_section_index_at(position_seconds);
        if(index == -1)
            return;

        sections.erase(sections.begin() + index);
        notify_changed();
    }

    void VideoSectionsTimeline::remove_all_sections() {
        if(sections.empty())
            return;

        stop_section_edge_drag();
        sections.clear();
        notify_changed();
    }

    void VideoSectionsTimeline::set_sections(std::vector<VideoSection> sections) {
        stop_section_edge_drag();
        this->sections = std::move(sections);
        remove_short_sections();
    }

    const std::vector<VideoSection>& VideoSectionsTimeline::get_sections() const {
        return sections;
    }

    double VideoSectionsTimeline::x_to_seconds(mgl::FloatRect rect, float x) const {
        return get_media_track_fraction(rect, x) * duration_seconds;
    }

    float VideoSectionsTimeline::seconds_to_x(mgl::FloatRect rect, double seconds) const {
        if(duration_seconds <= 0.0)
            return rect.position.x;
        return rect.position.x + rect.size.x * (float)std::clamp(seconds / duration_seconds, 0.0, 1.0);
    }

    int VideoSectionsTimeline::get_section_index_at(double seconds) const {
        for(size_t i = 0; i < sections.size(); ++i) {
            if(seconds >= sections[i].start_seconds && seconds <= sections[i].end_seconds)
                return (int)i;
        }
        return -1;
    }

    int VideoSectionsTimeline::get_first_section_after(double seconds) const {
        for(size_t i = 0; i < sections.size(); ++i) {
            if(sections[i].start_seconds > seconds)
                return (int)i;
        }
        return -1;
    }

    int VideoSectionsTimeline::get_last_section_before(double seconds) const {
        for(int i = (int)sections.size() - 1; i >= 0; --i) {
            if(sections[i].end_seconds < seconds)
                return i;
        }
        return -1;
    }

    VideoSectionsTimeline::Gap VideoSectionsTimeline::get_free_gap_at(double seconds) const {
        Gap gap = {0.0, duration_seconds};
        for(const VideoSection &section : sections) {
            if(section.end_seconds <= seconds) {
                gap.start_seconds = section.end_seconds;
            } else if(section.start_seconds >= seconds) {
                gap.end_seconds = section.start_seconds;
                break;
            }
        }
        return gap;
    }

    void VideoSectionsTimeline::add_section(VideoSection section) {
        if(section.end_seconds - section.start_seconds < min_section_seconds)
            return;

        auto it = std::upper_bound(sections.begin(), sections.end(), section, [](const VideoSection &a, const VideoSection &b) {
            return a.start_seconds < b.start_seconds;
        });
        sections.insert(it, section);
        notify_changed();
    }

    bool VideoSectionsTimeline::start_section_creation_drag(mgl::FloatRect rect, mgl::vec2f mouse_pos) {
        if(duration_seconds <= 0.0)
            return false;

        const double seconds = x_to_seconds(rect, mouse_pos.x);
        begin_section_drag(DragType::SECTION_CREATION, seconds, seconds, -1);
        return true;
    }

    void VideoSectionsTimeline::begin_section_drag(DragType type, double anchor_seconds, double position_seconds, int replaced_section_index) {
        drag = type;
        section_drag = { anchor_seconds, position_seconds, replaced_section_index };
        if(on_scrub_start)
            on_scrub_start(position_seconds / duration_seconds);
    }

    void VideoSectionsTimeline::apply_section_drag() {
        const double from_seconds = std::min(section_drag.anchor_seconds, section_drag.position_seconds);
        const double to_seconds = std::max(section_drag.anchor_seconds, section_drag.position_seconds);
        if(to_seconds - from_seconds < min_section_seconds)
            return;

        if(section_drag.replaced_section_index >= 0)
            sections.erase(sections.begin() + section_drag.replaced_section_index);
        create_section(section_drag.anchor_seconds, section_drag.position_seconds);
    }

    bool VideoSectionsTimeline::is_section_drag() const {
        return drag == DragType::SECTION_EDGE || drag == DragType::SECTION_CREATION;
    }

    static bool is_inside_section(const VideoSection &section, double seconds) {
        return seconds > section.start_seconds && seconds < section.end_seconds;
    }

    void VideoSectionsTimeline::create_section(double drag_start_seconds, double drag_end_seconds) {
        const double from_seconds = std::min(drag_start_seconds, drag_end_seconds);
        const double to_seconds = std::max(drag_start_seconds, drag_end_seconds);
        if(to_seconds - from_seconds < min_section_seconds)
            return;

        const bool forward = drag_end_seconds > drag_start_seconds;
        std::vector<VideoSection> split_off_sections;
        for(auto it = sections.begin(); it != sections.end();) {
            const bool contains_drag_start = is_inside_section(*it, drag_start_seconds);
            const bool contains_drag_end = is_inside_section(*it, drag_end_seconds);
            if(contains_drag_start && contains_drag_end) {
                split_off_sections.push_back({to_seconds, it->end_seconds});
                it->end_seconds = from_seconds;
            } else if(contains_drag_start) {
                (forward ? it->end_seconds : it->start_seconds) = drag_start_seconds;
            } else if(contains_drag_end) {
                (forward ? it->start_seconds : it->end_seconds) = drag_end_seconds;
            } else if(it->start_seconds >= from_seconds && it->end_seconds <= to_seconds) {
                it = sections.erase(it);
                continue;
            }
            ++it;
        }

        sections.insert(sections.end(), split_off_sections.begin(), split_off_sections.end());
        std::sort(sections.begin(), sections.end(), [](const VideoSection &a, const VideoSection &b) {
            return a.start_seconds < b.start_seconds;
        });
        remove_short_sections();
        add_section({from_seconds, to_seconds});
    }

    bool VideoSectionsTimeline::start_drag(mgl::FloatRect rect, mgl::vec2f mouse_pos) {
        if(duration_seconds <= 0.0)
            return false;

        float closest_edge_distance = get_edge_handle_width();
        int closest_section_index = -1;
        bool closest_edge_is_start = false;
        for(size_t i = 0; i < sections.size(); ++i) {
            const float start_distance = std::abs(seconds_to_x(rect, sections[i].start_seconds) - mouse_pos.x);
            const float end_distance = std::abs(seconds_to_x(rect, sections[i].end_seconds) - mouse_pos.x);
            if(start_distance <= closest_edge_distance) {
                closest_edge_distance = start_distance;
                closest_section_index = (int)i;
                closest_edge_is_start = true;
            }
            if(end_distance <= closest_edge_distance) {
                closest_edge_distance = end_distance;
                closest_section_index = (int)i;
                closest_edge_is_start = false;
            }
        }

        if(closest_section_index != -1) {
            const VideoSection &section = sections[closest_section_index];
            const double edge_seconds = closest_edge_is_start ? section.start_seconds : section.end_seconds;
            const double anchor_seconds = closest_edge_is_start ? section.end_seconds : section.start_seconds;
            begin_section_drag(DragType::SECTION_EDGE, anchor_seconds, edge_seconds, closest_section_index);
            return true;
        }

        const double seconds = x_to_seconds(rect, mouse_pos.x);
        drag = DragType::SEEK;
        if(on_scrub_start)
            on_scrub_start(seconds / duration_seconds);
        return true;
    }

    void VideoSectionsTimeline::update_drag(mgl::FloatRect rect, float x) {
        if(drag == DragType::NONE)
            return;

        const double seconds = x_to_seconds(rect, x);
        if(drag == DragType::SEEK) {
            scrub_to(seconds);
            return;
        }

        section_drag.position_seconds = seconds;
        scrub_to(seconds);
    }

    void VideoSectionsTimeline::stop_drag() {
        if(drag == DragType::NONE)
            return;

        const DragType finished_drag = drag;
        drag = DragType::NONE;
        if(on_scrub_end)
            on_scrub_end();

        if(finished_drag == DragType::SECTION_EDGE || finished_drag == DragType::SECTION_CREATION)
            apply_section_drag();
    }

    bool VideoSectionsTimeline::is_dragging() const {
        return drag != DragType::NONE;
    }

    void VideoSectionsTimeline::scrub_to(double seconds) {
        if(on_scrub && duration_seconds > 0.0)
            on_scrub(seconds / duration_seconds);
    }

    void VideoSectionsTimeline::notify_changed() {
        if(on_changed)
            on_changed();
    }
}
