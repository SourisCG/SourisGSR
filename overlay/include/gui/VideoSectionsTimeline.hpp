#pragma once

#include "../VideoSection.hpp"

#include <mglpp/system/FloatRect.hpp>

#include <functional>
#include <vector>

namespace mgl {
    class Window;
}

namespace gsr {
    class VideoSectionsTimeline {
    public:
        VideoSectionsTimeline() = default;
        VideoSectionsTimeline(const VideoSectionsTimeline&) = delete;
        VideoSectionsTimeline& operator=(const VideoSectionsTimeline&) = delete;

        void draw(mgl::Window &window, mgl::FloatRect rect) const;

        bool start_drag(mgl::FloatRect rect, mgl::vec2f mouse_pos);
        bool start_section_creation_drag(mgl::FloatRect rect, mgl::vec2f mouse_pos);
        void update_drag(mgl::FloatRect rect, float x);
        void stop_drag();
        bool is_dragging() const;

        void set_playback_progress(double position_seconds, double duration_seconds);
        void insert_section_at_playback_position();
        void set_section_start_at_playback_position();
        void set_section_end_at_playback_position();
        void remove_section_at_playback_position();
        void remove_all_sections();

        void set_sections(std::vector<VideoSection> sections);
        const std::vector<VideoSection>& get_sections() const;

        std::function<void(double fraction)> on_scrub_start;
        std::function<void(double fraction)> on_scrub;
        std::function<void()> on_scrub_end;
        std::function<void()> on_changed;
    private:
        enum class DragType {
            NONE,
            SEEK,
            SECTION_EDGE,
            SECTION_CREATION
        };

        struct SectionDrag {
            double anchor_seconds = 0.0;
            double position_seconds = 0.0;
            int replaced_section_index = -1;
        };

        struct Gap {
            double start_seconds = 0.0;
            double end_seconds = 0.0;
        };

        double x_to_seconds(mgl::FloatRect rect, float x) const;
        float seconds_to_x(mgl::FloatRect rect, double seconds) const;

        int get_section_index_at(double seconds) const;
        int get_first_section_after(double seconds) const;
        int get_last_section_before(double seconds) const;
        Gap get_free_gap_at(double seconds) const;
        void add_section(VideoSection section);
        void create_section(double drag_start_seconds, double drag_end_seconds);
        void begin_section_drag(DragType type, double anchor_seconds, double position_seconds, int replaced_section_index);
        void apply_section_drag();
        bool is_section_drag() const;
        void fit_sections_to_duration();
        void remove_short_sections();
        void stop_section_edge_drag();

        void scrub_to(double seconds);
        void notify_changed();

        void draw_section(mgl::Window &window, mgl::FloatRect rect, const VideoSection &section, bool selected) const;
    private:
        std::vector<VideoSection> sections;
        DragType drag = DragType::NONE;
        SectionDrag section_drag;
        double position_seconds = 0.0;
        double duration_seconds = 0.0;
    };
}
