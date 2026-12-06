#pragma once

#include <mglpp/system/MemoryMappedFile.hpp>
#include <mglpp/graphics/Color.hpp>
#include <mglpp/graphics/Texture.hpp>
#include <mglpp/graphics/Shader.hpp>
#include "GlobalHotkeys/ControllerHotkeys.hpp"

#include <memory>
#include <string>

namespace gsr {
    struct Config;
    struct GsrInfo;

    struct RoundedCorners {
        bool enabled = true;
        float radius_scale = 0.014f;
        std::unique_ptr<mgl::Shader> squircle_shader;
    };

    struct Theme {
        Theme() = default;
        Theme(const Theme&) = delete;
        Theme& operator=(const Theme&) = delete;

        float window_width = 0.0f;
        float window_height = 0.0f;

        std::string body_font_desc;
        std::string title_font_desc;
        std::string top_bar_font_desc;
        std::string camera_setup_font_desc;

        mgl::Texture combobox_arrow_texture;
        mgl::Texture settings_texture;
        mgl::Texture settings_small_texture;
        mgl::Texture settings_extra_small_texture;
        mgl::Texture video_editor_texture;
        mgl::Texture video_editor_small_texture;
        mgl::Texture folder_texture;
        mgl::Texture up_arrow_texture;
        mgl::Texture replay_button_texture;
        mgl::Texture record_button_texture;
        mgl::Texture stream_button_texture;
        mgl::Texture close_texture;
        mgl::Texture logo_texture;
        mgl::Texture checkbox_circle_texture;
        mgl::Texture checkbox_background_texture;
        mgl::Texture play_texture;
        mgl::Texture stop_texture;
        mgl::Texture pause_texture;
        mgl::Texture fullscreen_texture;
        mgl::Texture fullscreen_exit_texture;
        mgl::Texture volume_texture;
        mgl::Texture volume_muted_texture;
        mgl::Texture record_icon_texture;
        mgl::Texture replay_icon_texture;
        mgl::Texture stream_icon_texture;
        mgl::Texture video_editor_icon_texture;
        mgl::Texture save_texture;
        mgl::Texture screenshot_texture;
        mgl::Texture trash_texture;
        mgl::Texture masked_texture;
        mgl::Texture unmasked_texture;
        mgl::Texture warning_texture;
        mgl::Texture info_texture;
        mgl::Texture question_mark_texture;

        // Indexed by ControllerButton
        mgl::Texture playstation_button_textures[(int)ControllerButton::COUNT];
        mgl::Texture xbox_button_textures[(int)ControllerButton::COUNT];
        mgl::Texture generic_button_textures[(int)ControllerButton::COUNT];

        RoundedCorners rounded_corners;

        double double_click_timeout_seconds = 0.4;

        // Reloads fonts
        bool set_window_size(mgl::vec2i window_size);
    };

    enum class ControllerButtonIcons {
        XBOX,
        PLAYSTATION,
        GENERIC
    };

    ControllerButtonIcons controller_button_icons_from_string(const std::string &str);

    bool init_theme(const Config &config, const std::string &resources_path);
    void deinit_theme();
    Theme& get_theme();
    mgl::Texture* get_controller_button_texture(ControllerButton button, ControllerButtonIcons icons);

    struct ColorTheme {
        mgl::Color tint_color = mgl::Color(118, 185, 0);
        mgl::Color page_bg_color = mgl::Color(38, 43, 47);
        mgl::Color text_color = mgl::Color(255, 255, 255);
    };

    bool init_color_theme(const Config &config, const GsrInfo &gsr_info);
    void deinit_color_theme();
    ColorTheme& get_color_theme();
}