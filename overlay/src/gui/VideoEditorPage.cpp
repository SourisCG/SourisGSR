#include "../../include/gui/VideoEditorPage.hpp"
#include "../../include/gui/VideoSectionsTimeline.hpp"
#include "../../include/gui/DirectoryButton.hpp"
#include "../../include/gui/CustomRendererWidget.hpp"
#include "../../include/gui/GsrPage.hpp"
#include "../../include/gui/ScrollablePage.hpp"
#include "../../include/gui/Subsection.hpp"
#include "../../include/gui/VolumeSlider.hpp"
#include "../../include/gui/VideoEncodingOptions.hpp"
#include "../../include/gui/PageStack.hpp"
#include "../../include/gui/CheckBox.hpp"
#include "../../include/gui/ComboBox.hpp"
#include "../../include/gui/Label.hpp"
#include "../../include/gui/Image.hpp"
#include "../../include/gui/List.hpp"
#include "../../include/Config.hpp"
#include "../../include/VideoEditorJobs.hpp"
#include "../../include/VideoEditState.hpp"
#include "../../include/Utils.hpp"
#include "../../include/WinPath.hpp"
#include "../../include/Theme.hpp"
#include "../../include/Translation.hpp"

#include <mglpp/window/Event.hpp>
#include <mglpp/window/Window.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <stdio.h>
#include <string_view>

namespace gsr {
    static const float content_spacing_scale = 0.012f;
    static const float info_row_spacing_scale = 0.02f;
    static const float page_width_scale = 0.60f;
    static const double seek_step_seconds = 5.0;
    static const float video_height_to_width_ratio = 9.0f / 16.0f;
    static const size_t max_audio_track_name_length = 50;
    static const size_t max_video_filename_length = 100;
    static const std::string_view edited_suffix_prefix = " - edited ";
    static const std::string_view edited_date_pattern = "dddd-dd-dd_dd-dd-dd";

    static bool matches_date_pattern(std::string_view str) {
        if(str.size() != edited_date_pattern.size())
            return false;

        for(size_t i = 0; i < str.size(); ++i) {
            const bool matches = edited_date_pattern[i] == 'd' ? (str[i] >= '0' && str[i] <= '9') : str[i] == edited_date_pattern[i];
            if(!matches)
                return false;
        }
        return true;
    }

    static std::string_view remove_edited_suffixes(std::string_view name) {
        const size_t suffix_size = edited_suffix_prefix.size() + edited_date_pattern.size();
        while(name.size() >= suffix_size) {
            const std::string_view suffix = name.substr(name.size() - suffix_size);
            if(!starts_with(suffix, edited_suffix_prefix) || !matches_date_pattern(suffix.substr(edited_suffix_prefix.size())))
                break;
            name.remove_suffix(suffix_size);
        }
        return name;
    }

    static std::string to_lowercase(std::string str) {
        std::transform(str.begin(), str.end(), str.begin(), [](unsigned char c) { return std::tolower(c); });
        return str;
    }

    static bool container_supports_video_codec(const std::string &extension, std::string_view codec) {
        const std::string container = to_lowercase(extension);
        if(container == ".mkv" || container == ".mov")
            return true;
        if(container == ".mp4" || container == ".flv")
            return codec != "vp8";
        if(container == ".webm")
            return codec == "av1" || codec == "vp8" || codec == "vp9";
        return codec == "h264" || codec == "hevc";
    }

    static std::string get_output_extension(const std::string &source_extension, const VideoEncodingSettings &settings) {
        const std::string extension = settings.container == "source" ? source_extension : "." + settings.container;
        if(settings.video_codec != "source" && !container_supports_video_codec(extension, settings.video_codec))
            return ".mkv";
        return extension;
    }

    static std::string get_edited_video_filename(const std::string &video_filepath, const VideoEncodingSettings &settings) {
        const std::string filename = filepath_get_filename(video_filepath.c_str());
        const std::string extension = filepath_get_file_extension(filename);
        const std::string_view name = remove_edited_suffixes(std::string_view(filename).substr(0, filename.size() - extension.size()));
        return std::string(name) + std::string(edited_suffix_prefix) + get_date_str(false) + get_output_extension(extension, settings);
    }

    static VideoEditorVideo get_video_options(const VideoEncodingSettings &settings) {
        VideoEditorVideo video;
        if(settings.video_codec != "source")
            video.codec = settings.video_codec;
        if(settings.file_size.enabled)
            video.target_size_mib = settings.file_size.target_mib;
        if(settings.resolution.enabled)
            video.resolution = mgl::vec2i(settings.resolution.width, settings.resolution.height);
        video.tonemap = settings.tonemap;
        video.yuv420 = settings.yuv420;
        return video;
    }

    VideoEditorPage::VideoEditorPage(PageStack *page_stack, const VideoEditorContext &context, const RecordedVideo &video) :
        StaticPage(mgl::vec2f(get_theme().window_width, get_theme().window_height).floor()),
        page_stack(page_stack),
        context(context),
        video(video),
        player_view(context.video_player)
    {
        VideoEditState edit_state = load_video_edit_state(video.filepath);
        last_position_seconds = edit_state.position_seconds;
        player_view.set_volume(std::clamp(context.config->video_editor_config.volume, 0, 100) / 100.0);
        player_view.set_audio_tracks_enabled(std::move(edit_state.audio_tracks));
        player_view.set_audio_track_volumes(std::move(edit_state.audio_track_volumes));
        merge_audio_tracks = edit_state.merge_audio_tracks;
        player_view.on_audio_tracks_loaded = [this]() {
            show_audio_tracks();
        };
        player_view.play(video.filepath, edit_state.position_seconds);

        auto content_page = std::make_unique<GsrPage>(TR("Video editor"), "");
        content_page->set_width(std::max(content_page->get_size().x, page_width_scale * get_theme().window_width));
        content_page->set_icon(&get_theme().video_editor_texture);
        content_page->add_button(TR("Render"), "render", get_color_theme().tint_color);
        content_page->add_button(TR("Open folder"), "open_folder", get_color_theme().page_bg_color);
        content_page->add_button(TR("Back"), "back", get_color_theme().page_bg_color);
        content_page->on_click = [this, page_stack](const std::string &id) {
            if(id == "render")
                render_video();
            else if(id == "open_folder")
                open_video_folder();
            else if(id == "back")
                page_stack->pop();
        };
        content_page->add_widget(create_content(content_page->get_inner_size(), edit_state.encoding));
        add_widget(std::move(content_page));

        timeline_ptr = &player_view.get_sections_timeline();
        timeline_ptr->set_sections(std::move(edit_state.sections));
        player_view.set_only_play_sections(context.config->video_editor_config.only_play_sections);
        player_view.on_sections_size_changed = [this](std::optional<int64_t> sections_size_bytes) {
            update_info_row(sections_size_bytes);
        };
    }

    bool VideoEditorPage::on_event(mgl::Event &event, mgl::Window &window, mgl::vec2f offset) {
        if((event.type == mgl::Event::MouseButtonPressed || event.type == mgl::Event::MouseButtonReleased) && event.mouse_button.button == mgl::Mouse::Left)
            left_mouse_held = event.type == mgl::Event::MouseButtonPressed;

        const bool is_key_event = event.type == mgl::Event::KeyPressed || event.type == mgl::Event::KeyReleased;
        if(player_view.is_fullscreen()) {
            if(!is_key_event || !handle_shortcut(event))
                player_view.on_event(event, window, get_fullscreen_rect());
            return false;
        }

        if(!StaticPage::on_event(event, window, offset))
            return false;

        return !is_key_event || !handle_shortcut(event);
    }

    void VideoEditorPage::update() {
        if(page_stack->top() != this)
            player_view.pause();

        player_view.update();
    }

    void VideoEditorPage::draw(mgl::Window &window, mgl::vec2f offset) {
        if(!player_view.is_fullscreen()) {
            StaticPage::draw(window, offset);
            return;
        }

        const mgl::FloatRect fullscreen_rect = get_fullscreen_rect();
        const mgl::Scissor prev_scissor = window.get_scissor();
        window.set_scissor({fullscreen_rect.position.to_vec2i(), fullscreen_rect.size.to_vec2i()});
        player_view.draw(window, fullscreen_rect);
        window.set_scissor(prev_scissor);
    }

    static VideoEditorPage::Shortcut get_shortcut(mgl::Keyboard::Key key) {
        switch(key) {
            case mgl::Keyboard::Insert: return VideoEditorPage::Shortcut::INSERT_SECTION;
            case mgl::Keyboard::Home:   return VideoEditorPage::Shortcut::SET_SECTION_START;
            case mgl::Keyboard::End:    return VideoEditorPage::Shortcut::SET_SECTION_END;
            case mgl::Keyboard::Delete: return VideoEditorPage::Shortcut::REMOVE_SECTION;
            case mgl::Keyboard::Space:  return VideoEditorPage::Shortcut::TOGGLE_PAUSE;
            case mgl::Keyboard::F:      return VideoEditorPage::Shortcut::TOGGLE_FULLSCREEN;
            case mgl::Keyboard::Period: return VideoEditorPage::Shortcut::STEP_FRAME_FORWARD;
            case mgl::Keyboard::Comma:  return VideoEditorPage::Shortcut::STEP_FRAME_BACKWARD;
            case mgl::Keyboard::Right:  return VideoEditorPage::Shortcut::SEEK_FORWARD;
            case mgl::Keyboard::Left:   return VideoEditorPage::Shortcut::SEEK_BACKWARD;
            default:                    return VideoEditorPage::Shortcut::NONE;
        }
    }

    static bool is_repeatable_shortcut(VideoEditorPage::Shortcut shortcut) {
        switch(shortcut) {
            case VideoEditorPage::Shortcut::STEP_FRAME_FORWARD:
            case VideoEditorPage::Shortcut::STEP_FRAME_BACKWARD:
            case VideoEditorPage::Shortcut::SEEK_FORWARD:
            case VideoEditorPage::Shortcut::SEEK_BACKWARD:
                return true;
            default:
                return false;
        }
    }

    bool VideoEditorPage::handle_shortcut(const mgl::Event &event) {
        const Shortcut shortcut = get_shortcut(event.key.code);
        if(shortcut == Shortcut::NONE)
            return false;

        const uint32_t shortcut_bit = 1u << (uint32_t)shortcut;
        if(event.type == mgl::Event::KeyReleased) {
            held_shortcuts &= ~shortcut_bit;
            return true;
        }

        if((held_shortcuts & shortcut_bit) && !is_repeatable_shortcut(shortcut))
            return true;

        held_shortcuts |= shortcut_bit;
        run_shortcut(shortcut);
        return true;
    }

    void VideoEditorPage::run_shortcut(Shortcut shortcut) {
        switch(shortcut) {
            case Shortcut::INSERT_SECTION:
                timeline_ptr->insert_section_at_playback_position();
                break;
            case Shortcut::SET_SECTION_START:
                timeline_ptr->set_section_start_at_playback_position();
                break;
            case Shortcut::SET_SECTION_END:
                timeline_ptr->set_section_end_at_playback_position();
                break;
            case Shortcut::REMOVE_SECTION:
                timeline_ptr->remove_section_at_playback_position();
                break;
            case Shortcut::TOGGLE_PAUSE:
                player_view.toggle_pause();
                break;
            case Shortcut::TOGGLE_FULLSCREEN:
                if(!left_mouse_held)
                    player_view.toggle_fullscreen();
                break;
            case Shortcut::STEP_FRAME_FORWARD:
                player_view.step_frames(1);
                break;
            case Shortcut::STEP_FRAME_BACKWARD:
                player_view.step_frames(-1);
                break;
            case Shortcut::SEEK_FORWARD:
                player_view.seek_relative(seek_step_seconds, SeekMode::FAST);
                break;
            case Shortcut::SEEK_BACKWARD:
                player_view.seek_relative(-seek_step_seconds, SeekMode::FAST);
                break;
            case Shortcut::NONE:
                break;
        }
    }

    void VideoEditorPage::on_navigate_away_from_page() {
        store_options();
        store_edit_state();
    }

    bool VideoEditorPage::is_fullscreen() const {
        return player_view.is_fullscreen();
    }

    std::unique_ptr<Widget> VideoEditorPage::create_content(mgl::vec2f size, const VideoEncodingSettings &encoding_settings) {
        auto scrollable_page = std::make_unique<ScrollablePage>(size);
        const mgl::vec2f content_size = scrollable_page->get_inner_size();

        const std::string filename = truncate_utf8(filepath_get_filename(video.filepath.c_str()), max_video_filename_length);
        auto title = std::make_unique<Label>(get_theme().title_font_desc.c_str(), filename.c_str(), get_color_theme().text_color);
        auto info_row = create_info_row();

        auto content_list = std::make_unique<List>(List::Orientation::VERTICAL);
        content_list->set_spacing(content_spacing_scale);
        const float max_video_height = content_size.y - title->get_size().y - info_row->get_size().y - content_list->get_spacing() * 2.0f;
        const float video_height = std::min(content_size.x * video_height_to_width_ratio, max_video_height);

        content_list->add_widget(std::move(title));
        content_list->add_widget(create_video_widget(mgl::vec2f(content_size.x, video_height).floor()));
        content_list->add_widget(std::move(info_row));
        content_list->add_widget(create_audio_tracks_subsection(content_size.x));
        content_list->add_widget(create_reencode_subsection(content_size.x, encoding_settings));
        content_list->add_widget(create_save_options());

        save_options.same_directory_checkbox->set_checked(context.config->video_editor_config.save_in_same_directory_as_video);

        scrollable_page->add_widget(std::move(content_list));
        return scrollable_page;
    }

    std::unique_ptr<Subsection> VideoEditorPage::create_audio_tracks_subsection(float width) {
        auto audio_tracks_list = std::make_unique<List>(List::Orientation::VERTICAL);
        audio_track_widgets.list = audio_tracks_list.get();

        auto subsection = std::make_unique<Subsection>(TR("Audio tracks"), std::move(audio_tracks_list), mgl::vec2f(width, 0.0f));
        subsection->set_visible(false);
        audio_track_widgets.subsection = subsection.get();
        return subsection;
    }

    void VideoEditorPage::show_audio_tracks() {
        const std::vector<PlayerAudioTrack> &tracks = player_view.get_audio_tracks();
        if(tracks.empty())
            return;

        std::vector<std::unique_ptr<CheckBox>> checkboxes;
        float max_checkbox_width = 0.0f;
        const std::vector<bool> &enabled = player_view.get_audio_tracks_enabled();
        for(size_t i = 0; i < tracks.size(); ++i) {
            const std::string name = tracks[i].name.empty() ? TRF("Audio track #%d", (int)i + 1) : tracks[i].name;
            const std::string display_name = truncate_utf8(name, max_audio_track_name_length);
            auto checkbox = std::make_unique<CheckBox>(get_theme().body_font_desc.c_str(), display_name.c_str());
            if(display_name != name)
                checkbox->set_tooltip_text(name);
            checkbox->set_checked(i >= enabled.size() || enabled[i]);
            checkbox->on_changed = [this, i](bool checked) {
                player_view.set_audio_track_enabled(i, checked);
            };
            audio_track_widgets.track_checkboxes.push_back(checkbox.get());
            max_checkbox_width = std::max(max_checkbox_width, checkbox->get_size().x);
            checkboxes.push_back(std::move(checkbox));
        }

        for(size_t i = 0; i < checkboxes.size(); ++i) {
            const mgl::vec2f checkbox_size = checkboxes[i]->get_size();
            auto track_row = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
            track_row->add_widget(std::move(checkboxes[i]));
            track_row->add_widget(std::make_unique<CustomRendererWidget>(mgl::vec2f(max_checkbox_width - checkbox_size.x, 0.0f)));
            track_row->add_widget(create_audio_track_volume_slider(i));
            audio_track_widgets.list->add_widget(std::move(track_row));
        }

        auto merge_checkbox = std::make_unique<CheckBox>(get_theme().body_font_desc.c_str(), TR("Merge audio tracks"));
        merge_checkbox->set_checked(merge_audio_tracks);
        merge_checkbox->on_changed = [this](bool checked) {
            merge_audio_tracks = checked;
        };
        audio_track_widgets.merge_checkbox = merge_checkbox.get();
        audio_track_widgets.list->add_widget(std::move(merge_checkbox));

        audio_track_widgets.subsection->set_visible(true);
    }

    std::unique_ptr<VolumeSlider> VideoEditorPage::create_audio_track_volume_slider(size_t track_index) {
        auto slider = std::make_unique<VolumeSlider>();
        const std::vector<double> &volumes = player_view.get_audio_track_volumes();
        slider->set_volume(track_index < volumes.size() ? volumes[track_index] : 1.0);
        slider->on_changed = [this, track_index](double volume) {
            player_view.set_audio_track_volume(track_index, volume);
        };
        return slider;
    }

    std::unique_ptr<List> VideoEditorPage::create_info_row() {
        auto source_size_label = std::make_unique<Label>(get_theme().body_font_desc.c_str(), "", get_color_theme().text_color);
        source_size_label_ptr = source_size_label.get();

        auto sections_length_label = std::make_unique<Label>(get_theme().body_font_desc.c_str(), "", get_color_theme().text_color);
        sections_length_label_ptr = sections_length_label.get();
        update_info_row(std::nullopt);

        auto info_row = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        info_row->set_spacing(info_row_spacing_scale);
        info_row->add_widget(create_hotkeys_hint());
        info_row->add_widget(std::move(source_size_label));
        info_row->add_widget(std::move(sections_length_label));
        return info_row;
    }

    void VideoEditorPage::update_info_row(std::optional<int64_t> sections_size_bytes) {
        sections_length_label_ptr->set_visible(sections_size_bytes.has_value());
        if(sections_size_bytes) {
            const std::string length = format_minutes_seconds(get_sections_duration_seconds(timeline_ptr->get_sections()));
            sections_length_label_ptr->set_text(TRF("Combined length of the sections: %s", length.c_str()));
        }

        const int64_t size_bytes = sections_size_bytes ? *sections_size_bytes : video.file_size;
        if(size_bytes < 0) {
            source_size_label_ptr->set_text("");
            return;
        }

        const std::string size = format_mebibytes(bytes_to_mebibytes(size_bytes), 1);
        source_size_label_ptr->set_text(sections_size_bytes ? TRF("Estimated size of the sections: %s", size.c_str()) : TRF("Source file size: %s", size.c_str()));
    }

    std::unique_ptr<List> VideoEditorPage::create_hotkeys_hint() {
        auto label = std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("See hotkeys:"), get_color_theme().text_color);
        const float icon_size = label->get_size().y;

        auto info = std::make_unique<Image>(&get_theme().question_mark_texture, mgl::vec2f(icon_size, icon_size), Image::ScaleBehavior::SCALE);
        info->set_tooltip_text(
            TR("Space: Pause or resume the video\n"
               "F: Toggle fullscreen\n"
               "Escape: Exit fullscreen\n"
               ".: Pause and step one frame forward\n"
               ",: Pause and step one frame backward\n"
               "Right arrow: Seek 5 seconds forward\n"
               "Left arrow: Seek 5 seconds backward\n"
               "Insert: Insert a section at the current position, splitting the section the position is in\n"
               "Home: Set the start of a section at the current position\n"
               "End: Set the end of a section at the current position\n"
               "Delete: Remove the section at the current position\n"
               "Right click and drag in the playback bar: Create a section\n"
               "Left click and drag the edge of a section: Move it")
        );
        Image *info_ptr = info.get();
        info->on_mouse_move = [info_ptr](bool inside) {
            if(inside)
                set_current_tooltip(info_ptr);
            else
                remove_as_current_tooltip(info_ptr);
        };

        auto hotkeys_hint = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        hotkeys_hint->add_widget(std::move(label));
        hotkeys_hint->add_widget(std::move(info));
        return hotkeys_hint;
    }

    std::unique_ptr<CustomRendererWidget> VideoEditorPage::create_video_widget(mgl::vec2f size) {
        auto video_widget = std::make_unique<CustomRendererWidget>(size);
        video_widget->draw_handler = [this](mgl::Window &window, mgl::vec2f pos, mgl::vec2f size) {
            player_view.draw(window, mgl::FloatRect(pos, size));
        };
        video_widget->event_handler = [this](mgl::Event &event, mgl::Window &window, mgl::vec2f pos, mgl::vec2f size) {
            return player_view.on_event(event, window, mgl::FloatRect(pos, size));
        };
        return video_widget;
    }

    std::unique_ptr<Subsection> VideoEditorPage::create_reencode_subsection(float width, const VideoEncodingSettings &encoding_settings) {
        auto encoding_options = std::make_unique<VideoEncodingOptions>(encoding_settings, *context.gsr_info);
        encoding_options->on_preset_selected = [this](VideoEncodingPreset preset) {
            apply_preset_audio(preset);
        };
        encoding_options_ptr = encoding_options.get();
        return std::make_unique<Subsection>(TR("Re-encode"), std::move(encoding_options), mgl::vec2f(width, 0.0f));
    }

    void VideoEditorPage::apply_preset_audio(VideoEncodingPreset preset) {
        if(preset == VideoEncodingPreset::SOURCE)
            return;

        std::vector<CheckBox*> &track_checkboxes = audio_track_widgets.track_checkboxes;
        if(preset == VideoEncodingPreset::FOURCHAN_NO_AUDIO) {
            for(CheckBox *checkbox : track_checkboxes) {
                checkbox->set_checked(false);
            }
            return;
        }

        const bool any_track_enabled = std::any_of(track_checkboxes.begin(), track_checkboxes.end(), [](const CheckBox *checkbox) {
            return checkbox->is_checked();
        });
        if(!any_track_enabled) {
            for(CheckBox *checkbox : track_checkboxes) {
                checkbox->set_checked(true);
            }
        }

        merge_audio_tracks = true;
        if(audio_track_widgets.merge_checkbox)
            audio_track_widgets.merge_checkbox->set_checked(true);
    }

    std::unique_ptr<List> VideoEditorPage::create_device_row() {
        auto device_combobox = std::make_unique<ComboBox>(get_theme().body_font_desc.c_str());
        device_combobox->add_item(TR("Auto"), "auto");
        device_combobox->add_item(TR("CPU"), "cpu");
        for(const VideoEditorGpu &gpu : context.editor_jobs->get_gpus()) {
            device_combobox->add_item(gpu.name + " (" + gpu.id + ")", gpu.id);
        }
        device_combobox->set_selected_item(context.config->video_editor_config.device, false, false);
        save_options.device_combobox = device_combobox.get();

        auto device_list = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        device_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Device to process the video with:"), get_color_theme().text_color));
        device_list->add_widget(std::move(device_combobox));
        return device_list;
    }

    std::unique_ptr<List> VideoEditorPage::create_save_options() {
        auto precise_cutting_checkbox = std::make_unique<CheckBox>(get_theme().body_font_desc.c_str(), TR("Precise cutting (slightly slower)"));
        precise_cutting_checkbox->set_checked(context.config->video_editor_config.precise_cutting);
        save_options.precise_cutting_checkbox = precise_cutting_checkbox.get();

        auto same_directory_checkbox = std::make_unique<CheckBox>(get_theme().body_font_desc.c_str(), TR("Save in the same directory as the video"));
        same_directory_checkbox->on_changed = [this](bool checked) {
            save_options.directory_list->set_visible(!checked);
        };
        save_options.same_directory_checkbox = same_directory_checkbox.get();

        auto directory_list = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        directory_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Directory to save videos:"), get_color_theme().text_color));
        auto directory_button = create_directory_button(page_stack, context.config->video_editor_config.save_directory, TR("Video editor"));
        save_options.directory_button = directory_button.get();
        directory_list->add_widget(std::move(directory_button));
        save_options.directory_list = directory_list.get();

        auto save_options_list = std::make_unique<List>(List::Orientation::VERTICAL);
        save_options_list->add_widget(create_device_row());
        save_options_list->add_widget(std::move(precise_cutting_checkbox));
        save_options_list->add_widget(std::move(same_directory_checkbox));
        save_options_list->add_widget(std::move(directory_list));
        return save_options_list;
    }

    mgl::FloatRect VideoEditorPage::get_fullscreen_rect() {
        return mgl::FloatRect(mgl::vec2f(0.0f, 0.0f), mgl::vec2f(get_theme().window_width, get_theme().window_height).floor());
    }

    void VideoEditorPage::store_options() {
        VideoEditorConfig &video_editor_config = context.config->video_editor_config;
        video_editor_config.only_play_sections = player_view.is_only_play_sections();
        video_editor_config.volume = (int32_t)std::lround(player_view.get_volume() * 100.0);
        video_editor_config.precise_cutting = save_options.precise_cutting_checkbox->is_checked();
        video_editor_config.device = std::string(save_options.device_combobox->get_selected_id());
        video_editor_config.save_in_same_directory_as_video = save_options.same_directory_checkbox->is_checked();
        video_editor_config.save_directory = save_options.directory_button->get_text();
        save_config(*context.config);
    }

    void VideoEditorPage::store_edit_state() {
        const PlaybackProgress progress = player_view.get_playback_progress();
        if(progress.duration_seconds > 0.0)
            last_position_seconds = progress.position_seconds;

        VideoEditState edit_state;
        edit_state.sections = timeline_ptr->get_sections();
        edit_state.position_seconds = last_position_seconds;
        edit_state.audio_tracks = player_view.get_audio_tracks_enabled();
        edit_state.audio_track_volumes = player_view.get_audio_track_volumes();
        edit_state.merge_audio_tracks = merge_audio_tracks;
        edit_state.encoding = encoding_options_ptr->get_settings();
        save_video_edit_state(video.filepath, edit_state);
    }

    std::optional<VideoEditorAudio> VideoEditorPage::get_audio_to_save() const {
        const std::vector<PlayerAudioTrack> &tracks = player_view.get_audio_tracks();
        if(tracks.empty())
            return std::nullopt;

        const std::vector<bool> &enabled = player_view.get_audio_tracks_enabled();
        const std::vector<double> &volumes = player_view.get_audio_track_volumes();
        VideoEditorAudio audio;
        audio.merge = merge_audio_tracks;
        for(size_t i = 0; i < tracks.size(); ++i) {
            if(i < enabled.size() && enabled[i])
                audio.streams.push_back({ tracks[i].stream_index, i < volumes.size() ? volumes[i] : 1.0 });
        }
        return audio;
    }

    VideoEditorOptions VideoEditorPage::get_editor_options() const {
        VideoEditorOptions options;
        options.precise = save_options.precise_cutting_checkbox->is_checked();
        options.audio = get_audio_to_save();

        const std::string_view device = save_options.device_combobox->get_selected_id();
        if(device != "auto")
            options.device = std::string(device);

        const VideoEncodingSettings settings = encoding_options_ptr->get_applied_settings();
        if(settings.audio_codec != "source")
            options.audio_codec = settings.audio_codec;
        options.video = get_video_options(settings);
        return options;
    }

    std::string VideoEditorPage::get_output_directory() const {
        const VideoEditorConfig &video_editor_config = context.config->video_editor_config;
        if(video_editor_config.save_in_same_directory_as_video)
            return filepath_get_directory(video.filepath.c_str());
        return video_editor_config.save_directory;
    }

    void VideoEditorPage::open_video_folder() {
        const std::string directory = filepath_get_directory(video.filepath.c_str());
        if(open_directory_in_file_manager(directory)) {
            context.hide_overlay();
            return;
        }

        fprintf(stderr, "gsr-ui error: failed to open the folder %s\n", directory.c_str());
        context.show_error(TR("Failed to open the folder"));
    }

    void VideoEditorPage::render_video() {
        store_options();

        const std::vector<VideoSection> &sections = timeline_ptr->get_sections();
        const VideoEditorOptions options = get_editor_options();
        std::string output_directory = get_output_directory();
        const std::string output_filename = get_edited_video_filename(video.filepath, encoding_options_ptr->get_applied_settings());
#ifdef _WIN32
        const std::string output_filepath = winpath::join(output_directory, output_filename);
#else
        const std::string output_filepath = output_directory + "/" + output_filename;
#endif
        if(context.editor_jobs->is_rendering_to(output_filepath))
            return;

        if(create_directory_recursive(output_directory.data()) != 0 || !context.editor_jobs->start(video, output_filepath, sections, options)) {
            fprintf(stderr, "gsr-ui error: failed to start rendering the edited video %s\n", output_filepath.c_str());
            context.show_error(TR("Failed to render the edited video"));
        }
    }
}
