#include "../../include/gui/VideoEncodingOptions.hpp"
#include "../../include/gui/Button.hpp"
#include "../../include/gui/CheckBox.hpp"
#include "../../include/gui/ComboBox.hpp"
#include "../../include/gui/Entry.hpp"
#include "../../include/gui/Label.hpp"
#include "../../include/GsrInfo.hpp"
#include "../../include/Theme.hpp"
#include "../../include/Utils.hpp"
#include "../../include/Translation.hpp"

#include <mglpp/graphics/Text.hpp>

#include <charconv>
#include <string>

namespace gsr {
    static const double min_target_file_size_mib = 0.1;
    static const double max_target_file_size_mib = 1 << 20;
    static const int max_target_file_size_decimals = 2;
    static const int max_resolution = 1 << 15;

    static float get_number_entry_width() {
        return 2.0f * mgl::Text::get_font_size_from_font_description(get_theme().body_font_desc.c_str()) * 4;
    }

    static std::unique_ptr<Entry> create_number_entry(double min_value, double max_value, int max_decimals) {
        auto entry = std::make_unique<Entry>(get_theme().body_font_desc.c_str(), "", get_number_entry_width());
        entry->set_number_mode(true, min_value, max_value, max_decimals);
        return entry;
    }

    template <typename T>
    static T parse_entry_number(const Entry *entry, T default_value) {
        const std::string_view text = entry->get_text();
        T value = 0;
        const std::from_chars_result result = std::from_chars(text.data(), text.data() + text.size(), value);
        return result.ec == std::errc() && result.ptr == text.data() + text.size() && value > 0 ? value : default_value;
    }

    static std::unique_ptr<Label> create_label(const char *text) {
        return std::make_unique<Label>(get_theme().body_font_desc.c_str(), text, get_color_theme().text_color);
    }

    static std::unique_ptr<CheckBox> create_checkbox(const char *text) {
        return std::make_unique<CheckBox>(get_theme().body_font_desc.c_str(), text);
    }

    static std::unique_ptr<List> create_row() {
        return std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
    }

    static std::unique_ptr<List> create_toggled_inputs_row(const char *checkbox_text, std::unique_ptr<List> inputs, CheckBox *&checkbox_ptr, List *&inputs_ptr) {
        inputs_ptr = inputs.get();
        auto checkbox = create_checkbox(checkbox_text);
        checkbox->on_changed = [inputs_ptr](bool checked) {
            inputs_ptr->set_visible(checked);
        };
        checkbox_ptr = checkbox.get();

        auto row = create_row();
        row->add_widget(std::move(checkbox));
        row->add_widget(std::move(inputs));
        return row;
    }

    const char* get_video_codec_name(std::string_view codec) {
        if(codec == "h264") return TR("H264");
        if(codec == "hevc") return TR("HEVC");
        if(codec == "av1")  return TR("AV1");
        if(codec == "vp8")  return TR("VP8");
        if(codec == "vp9")  return TR("VP9");
        return TR("Source");
    }

    const char* get_audio_codec_name(std::string_view codec) {
        if(codec == "opus") return "Opus";
        if(codec == "aac")  return TR("AAC");
        return TR("Source");
    }

    static void add_video_codec_item(ComboBox *combobox, const char *id, bool hardware_supported) {
        const char *name = get_video_codec_name(id);
        const std::string text = hardware_supported ? std::string(name) : std::string(name) + " " + TR("(software)");
        combobox->add_item(text, id);
    }

    static VideoEncodingSettings get_preset_settings(VideoEncodingPreset preset, VideoEncodingSettings settings) {
        switch(preset) {
            case VideoEncodingPreset::SOURCE: {
                const bool enabled = settings.enabled;
                settings = VideoEncodingSettings{};
                settings.enabled = enabled;
                break;
            }
            case VideoEncodingPreset::FOURCHAN:
            case VideoEncodingPreset::FOURCHAN_NO_AUDIO:
                settings.video_codec = "vp9";
                settings.audio_codec = "opus";
                settings.container = "webm";
                settings.file_size = { true, 4 };
                settings.resolution = { true, 1920, 1080 };
                settings.tonemap = true;
                settings.yuv420 = true;
                break;
            case VideoEncodingPreset::DISCORD:
                settings.video_codec = "h264";
                settings.audio_codec = "aac";
                settings.container = "mp4";
                settings.file_size = { true, 20 };
                settings.resolution.enabled = false;
                settings.tonemap = true;
                settings.yuv420 = true;
                break;
        }
        return settings;
    }

    VideoEncodingOptions::VideoEncodingOptions(const VideoEncodingSettings &settings, const GsrInfo &gsr_info) :
        List(List::Orientation::VERTICAL)
    {
        add_widget(create_enable_checkbox());
        add_widget(create_options_list(gsr_info));
        set_settings(settings);
    }

    std::unique_ptr<CheckBox> VideoEncodingOptions::create_enable_checkbox() {
        auto checkbox = create_checkbox(TR("Enable re-encoding"));
        checkbox->on_changed = [this](bool checked) {
            options_list->set_visible(checked);
        };
        enable_checkbox = checkbox.get();
        return checkbox;
    }

    std::unique_ptr<List> VideoEncodingOptions::create_options_list(const GsrInfo &gsr_info) {
        auto list = std::make_unique<List>(List::Orientation::VERTICAL);
        list->add_widget(create_codecs_row(gsr_info));
        list->add_widget(create_container_row());
        list->add_widget(create_file_size_row());
        list->add_widget(create_resolution_row());
        list->add_widget(create_tonemap_checkbox());
        list->add_widget(create_yuv420_checkbox());
        list->add_widget(create_preset_buttons());
        options_list = list.get();
        return list;
    }

    std::unique_ptr<ComboBox> VideoEncodingOptions::create_video_codec_combobox(const GsrInfo &gsr_info) {
        const SupportedVideoCodecs &codecs = gsr_info.supported_video_codecs;
        auto combobox = std::make_unique<ComboBox>(get_theme().body_font_desc.c_str());
        combobox->add_item(TR("Source"), "source");
        add_video_codec_item(combobox.get(), "h264", codecs.h264);
        add_video_codec_item(combobox.get(), "hevc", codecs.hevc);
        add_video_codec_item(combobox.get(), "av1", codecs.av1);
        add_video_codec_item(combobox.get(), "vp8", codecs.vp8);
        add_video_codec_item(combobox.get(), "vp9", codecs.vp9);
        video_codec_combobox = combobox.get();
        return combobox;
    }

    std::unique_ptr<ComboBox> VideoEncodingOptions::create_audio_codec_combobox() {
        auto combobox = std::make_unique<ComboBox>(get_theme().body_font_desc.c_str());
        combobox->add_item(TR("Source"), "source");
        combobox->add_item(get_audio_codec_name("opus"), "opus");
        combobox->add_item(get_audio_codec_name("aac"), "aac");
        audio_codec_combobox = combobox.get();
        return combobox;
    }

    std::unique_ptr<List> VideoEncodingOptions::create_codecs_row(const GsrInfo &gsr_info) {
        auto row = create_row();
        row->add_widget(create_label(TR("Video codec:")));
        row->add_widget(create_video_codec_combobox(gsr_info));
        row->add_widget(create_label(TR("Audio codec:")));
        row->add_widget(create_audio_codec_combobox());
        return row;
    }

    std::unique_ptr<List> VideoEncodingOptions::create_container_row() {
        auto combobox = std::make_unique<ComboBox>(get_theme().body_font_desc.c_str());
        combobox->add_item(TR("Source"), "source");
        combobox->add_item("mp4", "mp4");
        combobox->add_item("mkv", "mkv");
        combobox->add_item("webm", "webm");
        container_combobox = combobox.get();

        auto row = create_row();
        row->add_widget(create_label(TR("Container:")));
        row->add_widget(std::move(combobox));
        return row;
    }

    std::unique_ptr<List> VideoEncodingOptions::create_file_size_row() {
        auto entry = create_number_entry(min_target_file_size_mib, max_target_file_size_mib, max_target_file_size_decimals);
        file_size.entry = entry.get();

        auto inputs = create_row();
        inputs->add_widget(std::move(entry));
        return create_toggled_inputs_row(TR("Target file size (MiB)"), std::move(inputs), file_size.checkbox, file_size.inputs);
    }

    std::unique_ptr<List> VideoEncodingOptions::create_resolution_row() {
        auto width_entry = create_number_entry(1, max_resolution, 0);
        resolution.width_entry = width_entry.get();
        auto height_entry = create_number_entry(1, max_resolution, 0);
        resolution.height_entry = height_entry.get();

        auto inputs = create_row();
        inputs->add_widget(std::move(width_entry));
        inputs->add_widget(create_label("x"));
        inputs->add_widget(std::move(height_entry));
        return create_toggled_inputs_row(TR("Resolution"), std::move(inputs), resolution.checkbox, resolution.inputs);
    }

    std::unique_ptr<CheckBox> VideoEncodingOptions::create_tonemap_checkbox() {
        auto checkbox = create_checkbox(TR("Tonemap to SDR"));
        tonemap_checkbox = checkbox.get();
        return checkbox;
    }

    std::unique_ptr<CheckBox> VideoEncodingOptions::create_yuv420_checkbox() {
        auto checkbox = create_checkbox(TR("Compress colors (Y'UV 4:2:0)"));
        yuv420_checkbox = checkbox.get();
        return checkbox;
    }

    std::unique_ptr<List> VideoEncodingOptions::create_preset_buttons() {
        auto row = create_row();
        row->add_widget(create_label(TR("Preset:")));
        const std::pair<const char*, VideoEncodingPreset> presets[] = {
            { TR("Source"), VideoEncodingPreset::SOURCE },
            { "4chan", VideoEncodingPreset::FOURCHAN },
            { TR("4chan (no audio)"), VideoEncodingPreset::FOURCHAN_NO_AUDIO },
            { "Discord", VideoEncodingPreset::DISCORD },
        };
        for(const auto &[text, preset] : presets) {
            auto button = std::make_unique<Button>(get_theme().body_font_desc.c_str(), text, mgl::vec2f(0.0f, 0.0f), mgl::Color(0, 0, 0, 120));
            button->on_click = [this, preset = preset]() {
                select_preset(preset);
            };
            row->add_widget(std::move(button));
        }
        return row;
    }

    void VideoEncodingOptions::select_preset(VideoEncodingPreset preset) {
        set_settings(get_preset_settings(preset, get_settings()));
        if(on_preset_selected)
            on_preset_selected(preset);
    }

    VideoEncodingSettings VideoEncodingOptions::get_settings() const {
        VideoEncodingSettings settings;
        settings.enabled = enable_checkbox->is_checked();
        settings.video_codec = std::string(video_codec_combobox->get_selected_id());
        settings.audio_codec = std::string(audio_codec_combobox->get_selected_id());
        settings.container = std::string(container_combobox->get_selected_id());
        settings.file_size = { file_size.checkbox->is_checked(), parse_entry_number(file_size.entry, settings.file_size.target_mib) };
        settings.resolution = {
            resolution.checkbox->is_checked(),
            parse_entry_number(resolution.width_entry, settings.resolution.width),
            parse_entry_number(resolution.height_entry, settings.resolution.height),
        };
        settings.tonemap = tonemap_checkbox->is_checked();
        settings.yuv420 = yuv420_checkbox->is_checked();
        return settings;
    }

    VideoEncodingSettings VideoEncodingOptions::get_applied_settings() const {
        return enable_checkbox->is_checked() ? get_settings() : VideoEncodingSettings{};
    }

    void VideoEncodingOptions::set_settings(const VideoEncodingSettings &settings) {
        enable_checkbox->set_checked(settings.enabled);
        video_codec_combobox->set_selected_item(settings.video_codec, false, false);
        audio_codec_combobox->set_selected_item(settings.audio_codec, false, false);
        container_combobox->set_selected_item(settings.container, false, false);

        file_size.entry->set_text(format_decimal_number(settings.file_size.target_mib, max_target_file_size_decimals));
        file_size.checkbox->set_checked(settings.file_size.enabled);

        resolution.width_entry->set_text(std::to_string(settings.resolution.width));
        resolution.height_entry->set_text(std::to_string(settings.resolution.height));
        resolution.checkbox->set_checked(settings.resolution.enabled);

        tonemap_checkbox->set_checked(settings.tonemap);
        yuv420_checkbox->set_checked(settings.yuv420);
    }
}
