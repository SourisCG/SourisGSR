#pragma once

#include "List.hpp"
#include "../VideoEditState.hpp"

#include <functional>
#include <stdint.h>
#include <string_view>

namespace gsr {
    struct GsrInfo;
    class CheckBox;
    class ComboBox;
    class Entry;

    const char* get_video_codec_name(std::string_view codec);
    const char* get_audio_codec_name(std::string_view codec);

    enum class VideoEncodingPreset {
        SOURCE,
        FOURCHAN,
        FOURCHAN_NO_AUDIO,
        DISCORD
    };

    class VideoEncodingOptions : public List {
    public:
        VideoEncodingOptions(const VideoEncodingSettings &settings, const GsrInfo &gsr_info);
        VideoEncodingOptions(const VideoEncodingOptions&) = delete;
        VideoEncodingOptions& operator=(const VideoEncodingOptions&) = delete;

        VideoEncodingSettings get_settings() const;
        VideoEncodingSettings get_applied_settings() const;
        void set_settings(const VideoEncodingSettings &settings);

        std::function<void(VideoEncodingPreset preset)> on_preset_selected;
    private:
        struct FileSizeWidgets {
            CheckBox *checkbox = nullptr;
            List *inputs = nullptr;
            Entry *entry = nullptr;
        };

        struct ResolutionWidgets {
            CheckBox *checkbox = nullptr;
            List *inputs = nullptr;
            Entry *width_entry = nullptr;
            Entry *height_entry = nullptr;
        };

        std::unique_ptr<CheckBox> create_enable_checkbox();
        std::unique_ptr<List> create_options_list(const GsrInfo &gsr_info);
        std::unique_ptr<ComboBox> create_video_codec_combobox(const GsrInfo &gsr_info);
        std::unique_ptr<ComboBox> create_audio_codec_combobox();
        std::unique_ptr<List> create_codecs_row(const GsrInfo &gsr_info);
        std::unique_ptr<List> create_container_row();
        std::unique_ptr<List> create_file_size_row();
        std::unique_ptr<List> create_resolution_row();
        std::unique_ptr<CheckBox> create_tonemap_checkbox();
        std::unique_ptr<CheckBox> create_yuv420_checkbox();
        std::unique_ptr<List> create_preset_buttons();
        void select_preset(VideoEncodingPreset preset);
    private:
        CheckBox *enable_checkbox = nullptr;
        List *options_list = nullptr;
        ComboBox *video_codec_combobox = nullptr;
        ComboBox *audio_codec_combobox = nullptr;
        ComboBox *container_combobox = nullptr;
        FileSizeWidgets file_size;
        ResolutionWidgets resolution;
        CheckBox *tonemap_checkbox = nullptr;
        CheckBox *yuv420_checkbox = nullptr;
    };
}
