#pragma once

#include "StaticPage.hpp"
#include "VideoEditorContext.hpp"
#include "VideoPlayerView.hpp"
#include "VideoEncodingOptions.hpp"
#include "../VideoEditorJobs.hpp"
#include "../VideoEditState.hpp"

#include <mglpp/system/FloatRect.hpp>
#include <mglpp/window/Keyboard.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace gsr {
    class PageStack;
    class Button;
    class CheckBox;
    class ComboBox;
    class Label;
    class List;
    class CustomRendererWidget;
    class Subsection;
    class VolumeSlider;
    class VideoSectionsTimeline;

    class VideoEditorPage : public StaticPage {
    public:
        VideoEditorPage(PageStack *page_stack, const VideoEditorContext &context, const RecordedVideo &video);
        VideoEditorPage(const VideoEditorPage&) = delete;
        VideoEditorPage& operator=(const VideoEditorPage&) = delete;

        bool on_event(mgl::Event &event, mgl::Window &window, mgl::vec2f offset) override;
        void draw(mgl::Window &window, mgl::vec2f offset) override;
        void update() override;
        void on_navigate_away_from_page() override;
        bool is_fullscreen() const override;

        enum class Shortcut {
            NONE,
            INSERT_SECTION,
            SET_SECTION_START,
            SET_SECTION_END,
            REMOVE_SECTION,
            TOGGLE_PAUSE,
            TOGGLE_FULLSCREEN,
            STEP_FRAME_FORWARD,
            STEP_FRAME_BACKWARD,
            SEEK_FORWARD,
            SEEK_BACKWARD
        };
    private:
        struct AudioTrackWidgets {
            Subsection *subsection = nullptr;
            List *list = nullptr;
            std::vector<CheckBox*> track_checkboxes;
            CheckBox *merge_checkbox = nullptr;
        };

        struct SaveOptionWidgets {
            ComboBox *device_combobox = nullptr;
            CheckBox *precise_cutting_checkbox = nullptr;
            CheckBox *same_directory_checkbox = nullptr;
            List *directory_list = nullptr;
            Button *directory_button = nullptr;
        };

        std::unique_ptr<Widget> create_content(mgl::vec2f size, const VideoEncodingSettings &encoding_settings);
        std::unique_ptr<CustomRendererWidget> create_video_widget(mgl::vec2f size);
        std::unique_ptr<List> create_info_row();
        std::unique_ptr<List> create_hotkeys_hint();
        void update_info_row(std::optional<int64_t> sections_size_bytes);
        std::unique_ptr<Subsection> create_audio_tracks_subsection(float width);
        std::unique_ptr<VolumeSlider> create_audio_track_volume_slider(size_t track_index);
        std::unique_ptr<Subsection> create_reencode_subsection(float width, const VideoEncodingSettings &encoding_settings);
        std::unique_ptr<List> create_device_row();
        std::unique_ptr<List> create_save_options();
        void apply_preset_audio(VideoEncodingPreset preset);
        void show_audio_tracks();

        static mgl::FloatRect get_fullscreen_rect();
        bool handle_shortcut(const mgl::Event &event);
        void run_shortcut(Shortcut shortcut);
        void render_video();
        void open_video_folder();
        void store_options();
        void store_edit_state();
        std::optional<VideoEditorAudio> get_audio_to_save() const;
        VideoEditorOptions get_editor_options() const;
        std::string get_output_directory() const;
    private:
        PageStack *page_stack = nullptr;
        VideoEditorContext context;
        RecordedVideo video;
        VideoPlayerView player_view;
        double last_position_seconds = 0.0;
        VideoSectionsTimeline *timeline_ptr = nullptr;
        Label *source_size_label_ptr = nullptr;
        Label *sections_length_label_ptr = nullptr;
        uint32_t held_shortcuts = 0;
        bool left_mouse_held = false;
        bool merge_audio_tracks = false;
        AudioTrackWidgets audio_track_widgets;
        VideoEncodingOptions *encoding_options_ptr = nullptr;
        SaveOptionWidgets save_options;
    };
}
