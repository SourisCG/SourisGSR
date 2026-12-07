#include "../../include/gui/SettingsPage.hpp"
#include "../../include/gui/GsrPage.hpp"
#include "../../include/gui/Label.hpp"
#include "../../include/gui/PageStack.hpp"
#include "../../include/gui/FileChooser.hpp"
#include "../../include/gui/Slider.hpp"
#include "../../include/gui/DirectoryButton.hpp"
#include "../../include/gui/ScrollablePage.hpp"
#include "../../include/gui/Subsection.hpp"
#include "../../include/gui/LineSeparator.hpp"
#include "../../include/gui/CustomRendererWidget.hpp"
#include "../../include/gui/Image.hpp"
#include "../../include/gui/Utils.hpp"
#include "../../include/Theme.hpp"
#include "../../include/GsrInfo.hpp"
#include "../../include/Utils.hpp"
#include "../../include/RecorderArgs.hpp"
#include "../../include/Translation.hpp"

#include <cctype>
#include <mglpp/window/Window.hpp>
#include <mglpp/window/Event.hpp>

#include <algorithm>
#include <cmath>
#include <fcntl.h>
#ifdef _WIN32
#include "../../include/Win32Compat.hpp"
#else
#include <unistd.h>
#endif
#include <string.h>
#include <charconv>

namespace gsr {
    static const char *custom_app_audio_tag = "[custom]";

    enum class AudioTrackType {
        DEVICE,
        APPLICATION,
        APPLICATION_CUSTOM
    };

    static const char* settings_page_type_to_title_text(SettingsPage::Type type) {
        switch(type) {
            case SettingsPage::Type::REPLAY: return TR("Instant Replay");
            case SettingsPage::Type::RECORD: return TR("Record");
            case SettingsPage::Type::STREAM: return TR("Livestream");
        }
        return "";
    }

    template <typename T>
    static T sv_to_int(std::string_view str) {
        T result = 0;
        std::from_chars(str.data(), str.data() + str.size(), result);
        return result;
    }

    // SourisGSR per-input recording-only volume: "id|vol=NN" suffix.
    // Returns base id without suffix and vol 0-200 (100 = default/omitted).
    static std::string souris_split_vol_suffix(const std::string &s, int &vol_out) {
        vol_out = 100;
        const size_t pos = s.rfind("|vol=");
        if(pos == std::string::npos)
            return s;
        const std::string num = s.substr(pos + 5);
        int v = 0;
        try { v = std::stoi(num); } catch(...) { return s; }
        if(v < 0) v = 0;
        if(v > 200) v = 200;
        vol_out = v;
        return s.substr(0, pos);
    }

    static std::string souris_with_vol_suffix(const std::string &id, int vol) {
        if(vol < 0) vol = 0;
        if(vol > 200) vol = 200;
        if(vol == 100)
            return id;
        return id + "|vol=" + std::to_string(vol);
    }

    // SourisGSR per-input recording-only volume slider (0-200, default 100).
    // Narrow bar with OBS-style stereo VU meter.
    static std::unique_ptr<Slider> souris_make_vol_slider(SettingsPage *page, MeterSourceType meter_source, int volume_category) {
        const char *font_desc = get_theme().body_font_desc.c_str();
        const float bar_w = 12.0f * mgl::Text::get_font_size_from_font_description(font_desc);
        auto slider = std::make_unique<Slider>(font_desc, 0, 200, 100, bar_w);
        slider->set_meter_source(meter_source);
        slider->enable_meter(true);
        slider->set_tooltip_text(TR("Volumen (0-200%, default 100%). Arrastra, usa flechas o rueda. Doble clic resetea a 100%."));
        slider->on_changed = [page, volume_category](int value) {
            if(page)
                page->on_volume_slider_changed(volume_category, value);
        };
        return slider;
    }

    static Slider* find_slider_in_widget(Widget *w) {
        if(!w) return nullptr;
        if(Slider *s = dynamic_cast<Slider*>(w)) return s;
        if(List *l = dynamic_cast<List*>(w)) {
            for(size_t i = 0; i < l->get_num_children(); ++i) {
                if(Slider *s = find_slider_in_widget(l->get_child_widget_by_index(i))) return s;
            }
        }
        return nullptr;
    }

    static ComboBox* find_combobox_in_widget(Widget *w) {
        if(!w) return nullptr;
        if(ComboBox *cb = dynamic_cast<ComboBox*>(w)) return cb;
        if(List *l = dynamic_cast<List*>(w)) {
            for(size_t i = 0; i < l->get_num_children(); ++i) {
                if(ComboBox *cb = find_combobox_in_widget(l->get_child_widget_by_index(i))) return cb;
            }
        }
        return nullptr;
    }

    static Entry* find_entry_in_widget(Widget *w) {
        if(!w) return nullptr;
        if(Entry *e = dynamic_cast<Entry*>(w)) return e;
        if(List *l = dynamic_cast<List*>(w)) {
            for(size_t i = 0; i < l->get_num_children(); ++i) {
                if(Entry *e = find_entry_in_widget(l->get_child_widget_by_index(i))) return e;
            }
        }
        return nullptr;
    }

    static Label* find_label_in_widget(Widget *w) {
        if(!w) return nullptr;
        if(Label *l = dynamic_cast<Label*>(w)) return l;
        if(List *lst = dynamic_cast<List*>(w)) {
            for(size_t i = 0; i < lst->get_num_children(); ++i) {
                if(Label *l = find_label_in_widget(lst->get_child_widget_by_index(i))) return l;
            }
        }
        return nullptr;
    }

    [[maybe_unused]] static int souris_slider_vol(Widget *w) {
        Slider *s = find_slider_in_widget(w);
        if(!s) return 100;
        return s->get_value();
    }

    static void souris_slider_set_vol(Widget *w, int vol) {
        if(Slider *s = find_slider_in_widget(w))
            s->set_value(vol);
    }

    [[maybe_unused]] static bool supports_vulkan_video_encoding(const SupportedVideoCodecs &supported_video_codecs) {
        return supported_video_codecs.h264_vulkan
            || supported_video_codecs.hevc_vulkan
            || supported_video_codecs.hevc_hdr_vulkan
            || supported_video_codecs.hevc_10bit_vulkan
            || supported_video_codecs.av1_vulkan
            || supported_video_codecs.av1_hdr_vulkan
            || supported_video_codecs.av1_10bit_vulkan;
    }

    static std::optional<std::string> webcam_get_name(std::string_view webcam_path) {
        std::optional<std::string> v4l2_device_name;

        if(!starts_with(webcam_path, "/dev/video"))
            return v4l2_device_name;

        const std::string_view path_filename = webcam_path.substr(5);

        char v4l2_device_name_path[64];
        snprintf(v4l2_device_name_path, sizeof(v4l2_device_name_path), "/sys/class/video4linux/%.*s/name", (int)path_filename.size(), path_filename.data());

        const int fd = open(v4l2_device_name_path, O_RDONLY);
        if(fd < 0)
            return v4l2_device_name;

        char webcam_name_buf[256];
        const ssize_t bytes_read = read(fd, webcam_name_buf, sizeof(webcam_name_buf));
        if(bytes_read > 0) {
            v4l2_device_name = std::string(webcam_name_buf, bytes_read);
            if(v4l2_device_name->back() == '\n')
                v4l2_device_name->pop_back();
            v4l2_device_name.value() += " (" + std::string(webcam_path) + ")";
        }

        close(fd);
        return v4l2_device_name;
    }

    SettingsPage::SettingsPage(Type type, const GsrInfo *gsr_info, Config &config, PageStack *page_stack, bool supports_window_title) :
        StaticPage(mgl::vec2f(get_theme().window_width, get_theme().window_height).floor()),
        type(type),
        config(config),
        gsr_info(gsr_info),
        page_stack(page_stack),
        supports_window_title(supports_window_title)
    {
        audio_devices = get_audio_devices();
        application_audio = get_application_audio();
        capture_options = get_supported_capture_options(*gsr_info);

        auto content_page = std::make_unique<GsrPage>(settings_page_type_to_title_text(type), TR("Settings"));
        content_page->add_button(TR("Back"), "back", get_color_theme().page_bg_color);
        content_page->on_click = [page_stack](const std::string &id) {
            if(id == "back")
                page_stack->pop();
        };
        content_page_ptr = content_page.get();
        add_widget(std::move(content_page));

        add_widgets();
        add_page_specific_widgets();
        load();
    }

    std::unique_ptr<RadioButton> SettingsPage::create_view_radio_button() {
        auto view_radio_button = std::make_unique<RadioButton>(get_theme().body_font_desc.c_str(), RadioButton::Orientation::HORIZONTAL);
        view_radio_button->add_item(TR("Simple view"), "simple");
        view_radio_button->add_item(TR("Advanced view"), "advanced");
        view_radio_button->set_horizontal_alignment(Widget::Alignment::CENTER);
        view_radio_button_ptr = view_radio_button.get();
        return view_radio_button;
    }

    std::unique_ptr<ComboBox> SettingsPage::create_record_area_box() {
        auto record_area_box = std::make_unique<ComboBox>(get_theme().body_font_desc.c_str());
        // TODO: Show options not supported but disable them
        if(capture_options.window)
            record_area_box->add_item(TR("Window"), "window");
        if(capture_options.focused)
            record_area_box->add_item(TR("Follow focused window"), "focused");
        if(capture_options.region)
            record_area_box->add_item(TR("Region"), "region");
        if(!capture_options.monitors.empty())
            record_area_box->add_item(TR("Focused monitor"), "focused_monitor");
        for(const auto &monitor : capture_options.monitors) {
            char name[256];
            if(starts_with(monitor.name, "window:")) {
                const size_t separator = monitor.name.find('|');
                const char *window_title = separator == std::string::npos ? monitor.name.c_str() + 7 : monitor.name.c_str() + separator + 1;
                snprintf(name, sizeof(name), TR("Window: %s"), window_title);
            } else {
                snprintf(name, sizeof(name), TR("Monitor %s (%dx%d)"), monitor.name.c_str(), monitor.size.x, monitor.size.y);
            }
            record_area_box->add_item(name, monitor.name);
        }
        if(capture_options.portal) {
#ifdef _WIN32
            record_area_box->add_item(TR("Select Screen / Window"), "portal");
#else
            record_area_box->add_item(TR("Select Game / Window (Wayland)"), "portal");
#endif
        }
        record_area_box_ptr = record_area_box.get();
        return record_area_box;
    }

    std::unique_ptr<Widget> SettingsPage::create_record_area() {
        auto record_area_list = std::make_unique<List>(List::Orientation::VERTICAL);
        record_area_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Capture source:"), get_color_theme().text_color));
        record_area_list->add_widget(create_record_area_box());
        return record_area_list;
    }

    std::unique_ptr<Entry> SettingsPage::create_area_width_entry() {
        auto area_width_entry = std::make_unique<Entry>(get_theme().body_font_desc.c_str(), "1920", 2.0f*mgl::Text::get_font_size_from_font_description(get_theme().body_font_desc.c_str()) * 4);
        area_width_entry->set_number_mode(true, 1, 1 << 15);
        area_width_entry_ptr = area_width_entry.get();
        return area_width_entry;
    }

    std::unique_ptr<Entry> SettingsPage::create_area_height_entry() {
        auto area_height_entry = std::make_unique<Entry>(get_theme().body_font_desc.c_str(), "1080", 2.0f*mgl::Text::get_font_size_from_font_description(get_theme().body_font_desc.c_str()) * 4);
        area_height_entry->set_number_mode(true, 1, 1 << 15);
        area_height_entry_ptr = area_height_entry.get();
        return area_height_entry;
    }

    std::unique_ptr<List> SettingsPage::create_area_size() {
        auto area_size_params_list = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        area_size_params_list->add_widget(create_area_width_entry());
        area_size_params_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), "x", get_color_theme().text_color));
        area_size_params_list->add_widget(create_area_height_entry());
        return area_size_params_list;
    }

    std::unique_ptr<List> SettingsPage::create_area_size_section() {
        auto area_size_list = std::make_unique<List>(List::Orientation::VERTICAL);
        area_size_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Area size:"), get_color_theme().text_color));
        area_size_list->add_widget(create_area_size());
        area_size_list_ptr = area_size_list.get();
        return area_size_list;
    }

    std::unique_ptr<Entry> SettingsPage::create_video_width_entry() {
        auto video_width_entry = std::make_unique<Entry>(get_theme().body_font_desc.c_str(), "1920", 2.0f*mgl::Text::get_font_size_from_font_description(get_theme().body_font_desc.c_str()) * 4);
        video_width_entry->set_number_mode(true, 1, 1 << 15);
        video_width_entry_ptr = video_width_entry.get();
        return video_width_entry;
    }

    std::unique_ptr<Entry> SettingsPage::create_video_height_entry() {
        auto video_height_entry = std::make_unique<Entry>(get_theme().body_font_desc.c_str(), "1080", 2.0f*mgl::Text::get_font_size_from_font_description(get_theme().body_font_desc.c_str()) * 4);
        video_height_entry->set_number_mode(true, 1, 1 << 15);
        video_height_entry_ptr = video_height_entry.get();
        return video_height_entry;
    }

    std::unique_ptr<ComboBox> SettingsPage::create_video_resolution_preset_box() {
        auto box = std::make_unique<ComboBox>(get_theme().body_font_desc.c_str());
        box->add_item(TR("Nativa / Original"), "native");
        box->add_item(TR("4K UHD (3840x2160)"), "3840x2160");
        box->add_item(TR("1440p QHD (2560x1440)"), "2560x1440");
        box->add_item(TR("1080p FHD (1920x1080)"), "1920x1080");
        box->add_item(TR("900p HD+ (1600x900)"), "1600x900");
        box->add_item(TR("720p HD (1280x720)"), "1280x720");
        box->add_item(TR("Personalizada..."), "custom");

        video_resolution_preset_box_ptr = box.get();

        box->on_selection_changed = [this](std::string_view, std::string_view id) {
            if(!video_width_entry_ptr || !video_height_entry_ptr || !change_video_resolution_checkbox_ptr)
                return;
            if(id == "native") {
                change_video_resolution_checkbox_ptr->set_checked(false);
            } else if(id == "3840x2160") {
                change_video_resolution_checkbox_ptr->set_checked(true);
                video_width_entry_ptr->set_text("3840");
                video_height_entry_ptr->set_text("2160");
            } else if(id == "2560x1440") {
                change_video_resolution_checkbox_ptr->set_checked(true);
                video_width_entry_ptr->set_text("2560");
                video_height_entry_ptr->set_text("1440");
            } else if(id == "1920x1080") {
                change_video_resolution_checkbox_ptr->set_checked(true);
                video_width_entry_ptr->set_text("1920");
                video_height_entry_ptr->set_text("1080");
            } else if(id == "1600x900") {
                change_video_resolution_checkbox_ptr->set_checked(true);
                video_width_entry_ptr->set_text("1600");
                video_height_entry_ptr->set_text("900");
            } else if(id == "1280x720") {
                change_video_resolution_checkbox_ptr->set_checked(true);
                video_width_entry_ptr->set_text("1280");
                video_height_entry_ptr->set_text("720");
            } else if(id == "custom") {
                change_video_resolution_checkbox_ptr->set_checked(true);
            }
        };

        return box;
    }

    std::unique_ptr<ComboBox> SettingsPage::create_scaler_mode_box() {
        auto box = std::make_unique<ComboBox>(get_theme().body_font_desc.c_str());
        box->add_item(TR("Lanczos-3 HQ (Máxima Fidelidad)"), "lanczos");
        box->add_item(TR("Área (Downscaling Nítido)"), "area");
        box->add_item(TR("Bicúbico (Equilibrado)"), "bicubic");
        box->add_item(TR("Bilinear (Rápido)"), "bilinear");
        scaler_mode_box_ptr = box.get();
        return box;
    }

    std::unique_ptr<List> SettingsPage::create_cas_sharpness_slider() {
        auto list = std::make_unique<List>(List::Orientation::VERTICAL);
        list->set_spacing(0.003f);

        auto header = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        header->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Nitidez CAS (FidelityFX): "), get_color_theme().text_color));

        auto val_label = std::make_unique<Label>(get_theme().body_font_desc.c_str(), "20%", get_color_theme().text_color);
        Label *val_ptr = val_label.get();
        header->add_widget(std::move(val_label));
        list->add_widget(std::move(header));

        const char *font_desc = get_theme().body_font_desc.c_str();
        const float bar_w = 12.0f * mgl::Text::get_font_size_from_font_description(font_desc);
        auto slider = std::make_unique<Slider>(font_desc, 0, 100, 20, bar_w);
        cas_sharpness_slider_ptr = slider.get();
        slider->on_changed = [val_ptr](int val) {
            val_ptr->set_text(std::to_string(val) + "%");
        };
        list->add_widget(std::move(slider));
        return list;
    }

    std::unique_ptr<Button> SettingsPage::create_reset_portal_button() {
        auto btn = std::make_unique<Button>(get_theme().body_font_desc.c_str(), TR("Cambiar Ventana / Pantalla de Captura"), mgl::vec2f(0.0f, 0.0f), mgl::Color(0, 0, 0, 120));
        btn->set_tooltip_text(TR("Borra el token guardado del portal Wayland para que puedas volver a elegir otra ventana o monitor"));
        btn->on_click = [btn_ptr = btn.get()]() {
            const std::string token_file = get_config_dir() + "/sgsr-ui-window-capture-token";
            file_remove(token_file.c_str());
            btn_ptr->set_text(TR("¡Listo! En la próxima grabación elegirás ventana"));
        };
        return btn;
    }

    std::unique_ptr<CheckBox> SettingsPage::create_remember_portal_window_checkbox() {
        auto cb = std::make_unique<CheckBox>(get_theme().body_font_desc.c_str(), TR("Recordar ventana seleccionada en Wayland"));
        cb->set_checked(false);
        remember_portal_window_checkbox_ptr = cb.get();
        return cb;
    }

    std::unique_ptr<List> SettingsPage::create_video_resolution() {
        auto area_size_params_list = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        area_size_params_list->add_widget(create_video_width_entry());
        area_size_params_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), "x", get_color_theme().text_color));
        area_size_params_list->add_widget(create_video_height_entry());
        return area_size_params_list;
    }

    std::unique_ptr<List> SettingsPage::create_video_resolution_section() {
        auto video_resolution_list = std::make_unique<List>(List::Orientation::VERTICAL);
        video_resolution_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Video resolution limit:"), get_color_theme().text_color));
        video_resolution_list->add_widget(create_video_resolution());
        video_resolution_list_ptr = video_resolution_list.get();
        return video_resolution_list;
    }

    std::unique_ptr<List> SettingsPage::create_reset_portal_selection_section() {
        auto reset_selection_button = std::make_unique<Button>(get_theme().body_font_desc.c_str(), TR("Reset selection"), mgl::vec2f(0.0f, 0.0f), mgl::Color(0, 0, 0, 120));
        reset_selection_button->on_click = [this] {
            if(on_reset_portal_selection)
                on_reset_portal_selection();
        };

        auto reset_portal_selection_list = std::make_unique<List>(List::Orientation::VERTICAL);
        reset_portal_selection_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), " ", get_color_theme().text_color));
        reset_portal_selection_list->add_widget(std::move(reset_selection_button));
        reset_portal_selection_list_ptr = reset_portal_selection_list.get();
        return reset_portal_selection_list;
    }

    std::unique_ptr<Widget> SettingsPage::create_change_video_resolution_section() {
        auto checkbox = std::make_unique<CheckBox>(get_theme().body_font_desc.c_str(), TR("Change video resolution"));
        change_video_resolution_checkbox_ptr = checkbox.get();
        return checkbox;
    }

    std::unique_ptr<Widget> SettingsPage::create_capture_target_section() {
        auto main_list = std::make_unique<List>(List::Orientation::VERTICAL);
        main_list->set_spacing(0.015f);

        auto capture_source_row = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        capture_source_row->set_spacing(0.02f);
        capture_source_row->add_widget(create_record_area());
        capture_source_row->add_widget(create_area_size_section());
        main_list->add_widget(std::move(capture_source_row));

        auto portal_controls_row = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        portal_controls_row->set_spacing(0.02f);
        portal_controls_row->add_widget(create_reset_portal_button());
        portal_controls_row->add_widget(create_remember_portal_window_checkbox());
        portal_controls_row_ptr = portal_controls_row.get();
        main_list->add_widget(std::move(portal_controls_row));

        auto scaling_box = std::make_unique<List>(List::Orientation::VERTICAL);
        scaling_box->set_spacing(0.01f);
        scaling_box->add_widget(create_change_video_resolution_section());

        auto resolution_row = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        resolution_row->set_spacing(0.02f);

        auto preset_col = std::make_unique<List>(List::Orientation::VERTICAL);
        preset_col->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Resolución de Salida:"), get_color_theme().text_color));
        preset_col->add_widget(create_video_resolution_preset_box());
        resolution_row->add_widget(std::move(preset_col));

        resolution_row->add_widget(create_video_resolution_section());

        auto scaler_col = std::make_unique<List>(List::Orientation::VERTICAL);
        scaler_col->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Algoritmo de Escalado:"), get_color_theme().text_color));
        scaler_col->add_widget(create_scaler_mode_box());
        resolution_row->add_widget(std::move(scaler_col));

        resolution_row->add_widget(create_cas_sharpness_slider());

        scaling_box->add_widget(std::move(resolution_row));
        main_list->add_widget(std::move(scaling_box));

        return std::make_unique<Subsection>(TR("Capture & Scaling"), std::move(main_list), mgl::vec2f(settings_scrollable_page_ptr->get_inner_size().x, 0.0f));
    }

    std::unique_ptr<List> SettingsPage::create_webcam_sources() {
        auto ll = std::make_unique<List>(List::Orientation::VERTICAL);
        ll->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Webcam source:"), get_color_theme().text_color));

        auto combobox = std::make_unique<ComboBox>(get_theme().body_font_desc.c_str());
        combobox->add_item(TR("None"), "");
        for(const GsrCamera &camera : capture_options.cameras) {
            const std::string camera_name = webcam_get_name(camera.path).value_or(camera.path);
            combobox->add_item(camera_name, camera.path);
        }
        webcam_sources_box_ptr = combobox.get();

        webcam_sources_box_ptr->on_selection_changed = [this](std::string_view, std::string_view id) {
            selected_camera = std::nullopt;
            selected_camera_setup = std::nullopt;
            webcam_video_format_box_ptr->clear_items();
            if(id == "") {
                webcam_body_list_ptr->set_visible(false);
                return;
            }

            auto it = std::find_if(capture_options.cameras.begin(), capture_options.cameras.end(), [&](const GsrCamera &camera) {
                return camera.path == id;
            });
            if(it == capture_options.cameras.end())
                return;

            webcam_body_list_ptr->set_visible(true);
            webcam_video_format_box_ptr->add_item(TR("Auto (recommended)"), "auto");

            if(!it->yuyv_setups.empty())
                webcam_video_format_box_ptr->add_item(TR("YUYV (Fastest)"), "yuyv");

            if(!it->mjpeg_setups.empty())
                webcam_video_format_box_ptr->add_item(TR("Motion-JPEG (Slower)"), "mjpeg");

            const std::string prev_webcam_video_format = get_current_record_options().webcam_video_format;
            webcam_video_format_box_ptr->set_selected_item(webcam_video_format_box_ptr->get_selected_id());
            webcam_video_format_box_ptr->set_selected_item(prev_webcam_video_format);
            selected_camera = *it;
        };

        ll->add_widget(std::move(combobox));
        return ll;
    }

    std::unique_ptr<List> SettingsPage::create_webcam_video_setups() {
        auto ll = std::make_unique<List>(List::Orientation::VERTICAL);
        ll->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Video setup:"), get_color_theme().text_color));

        auto combobox = std::make_unique<ComboBox>(get_theme().body_font_desc.c_str());
        webcam_video_setup_box_ptr = combobox.get();

        webcam_video_setup_box_ptr->on_selection_changed = [this](std::string_view, std::string_view id) {
            int camera_width = 0;
            int camera_height = 0;
            int camera_fps = 0;

            char id_str[256];
            snprintf(id_str, sizeof(id_str), "%.*s", (int)id.size(), id.data());
            sscanf(id_str, "%dx%d@%dhz", &camera_width, &camera_height, &camera_fps);

            RecordOptions &current_record_options = get_current_record_options();
            current_record_options.webcam_camera_width = camera_width;
            current_record_options.webcam_camera_height = camera_height;
            current_record_options.webcam_camera_fps = camera_fps;

            selected_camera_setup = GsrCameraSetup{mgl::vec2i{camera_width, camera_height}, camera_fps};
        };

        ll->add_widget(std::move(combobox));
        return ll;
    }

    static std::vector<GsrCameraSetup> sort_camera_setup(const std::vector<GsrCameraSetup> &setups) {
        auto result = setups;
        std::sort(result.begin(), result.end(), [](const auto &a, const auto &b) {
            const uint64_t area_a = (uint64_t)a.resolution.x * (uint64_t)a.resolution.y;
            const uint64_t area_b = (uint64_t)b.resolution.x * (uint64_t)b.resolution.y;
            if(area_a != area_b)
                return area_a > area_b;
            return a.fps > b.fps;
        });
        return result;
    }

    std::unique_ptr<List> SettingsPage::create_webcam_video_format() {
        auto ll = std::make_unique<List>(List::Orientation::VERTICAL);
        ll->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Video format:"), get_color_theme().text_color));

        auto combobox = std::make_unique<ComboBox>(get_theme().body_font_desc.c_str());
        webcam_video_format_box_ptr = combobox.get();

        webcam_video_format_box_ptr->on_selection_changed = [this](std::string_view, std::string_view id) {
            get_current_record_options().webcam_video_format = id;

            auto it = std::find_if(capture_options.cameras.begin(), capture_options.cameras.end(), [&](const GsrCamera &camera) {
                return camera.path == webcam_sources_box_ptr->get_selected_id();
            });
            if(it == capture_options.cameras.end())
                return;

            webcam_video_setup_box_ptr->clear_items();
            if(id == "yuyv") {
                const auto setups = sort_camera_setup(it->yuyv_setups);
                for(const auto &setup : setups) {
                    char setup_str[256];
                    snprintf(setup_str, sizeof(setup_str), "%dx%d@%dhz", setup.resolution.x, setup.resolution.y, setup.fps);
                    webcam_video_setup_box_ptr->add_item(setup_str, setup_str, false);
                }
            } else if(id == "mjpeg") {
                const auto setups = sort_camera_setup(it->mjpeg_setups);
                for(const auto &setup : setups) {
                    char setup_str[256];
                    snprintf(setup_str, sizeof(setup_str), "%dx%d@%dhz", setup.resolution.x, setup.resolution.y, setup.fps);
                    webcam_video_setup_box_ptr->add_item(setup_str, setup_str, false);
                }
            } else if(id == "auto") {
                auto setups = it->yuyv_setups;
                setups.insert(setups.end(), it->mjpeg_setups.begin(), it->mjpeg_setups.end());
                setups = sort_camera_setup(setups);
                setups.erase(std::unique(setups.begin(), setups.end(), [](const auto &a, const auto &b) {
                    return a.resolution.x == b.resolution.x && a.resolution.y == b.resolution.y && a.fps == b.fps;
                }), setups.end());

                for(const auto &setup : setups) {
                    char setup_str[256];
                    snprintf(setup_str, sizeof(setup_str), "%dx%d@%dhz", setup.resolution.x, setup.resolution.y, setup.fps);
                    webcam_video_setup_box_ptr->add_item(setup_str, setup_str, false);
                }
            }

            const RecordOptions &current_record_options = get_current_record_options();
            char webcam_setup_str[256];
            snprintf(webcam_setup_str, sizeof(webcam_setup_str), "%dx%d@%dhz", current_record_options.webcam_camera_width, current_record_options.webcam_camera_height, current_record_options.webcam_camera_fps);
            webcam_video_setup_box_ptr->set_selected_item(webcam_video_setup_box_ptr->get_selected_id());
            webcam_video_setup_box_ptr->set_selected_item(webcam_setup_str);
        };

        ll->add_widget(std::move(combobox));
        return ll;
    }

    std::unique_ptr<List> SettingsPage::create_webcam_video_setup_list() {
        auto list = std::make_unique<List>(List::Orientation::HORIZONTAL);
        list->add_widget(create_webcam_video_format());
        list->add_widget(create_webcam_video_setups());
        return list;
    }

    std::unique_ptr<Widget> SettingsPage::create_webcam_location_widget() {
        const float camera_screen_width = std::min(400.0f, (float)settings_scrollable_page_ptr->get_inner_size().x * 0.90f);
        camera_screen_size = mgl::vec2f(camera_screen_width, camera_screen_width * 0.5625);

        const float screen_border = 2.0f;
        const mgl::vec2f screen_border_size(screen_border, screen_border);
        screen_inner_size = mgl::vec2f(camera_screen_size - screen_border_size*2.0f);

        const mgl::vec2f bounding_box_size(30.0f, 30.0f);

        auto camera_location_widget = std::make_unique<CustomRendererWidget>(camera_screen_size);
        camera_location_widget->draw_handler = [this, screen_border_size, screen_border](mgl::Window &window, mgl::vec2f pos, mgl::vec2f size) {
            if(!selected_camera.has_value() || !selected_camera_setup.has_value())
                return;

            pos = pos.floor();
            size = size.floor();
            const mgl::vec2i mouse_pos = window.get_mouse_position();
            const mgl::vec2f webcam_box_min_size = clamp_keep_aspect_ratio(selected_camera_setup->resolution.to_vec2f(), screen_inner_size * 0.2f);

            if(moving_webcam_box) {
                webcam_box_pos = mouse_pos.to_vec2f() - screen_border_size - webcam_box_grab_offset - pos;
            } else if(webcam_resize_corner == WebcamBoxResizeCorner::BOTTOM_RIGHT) {
                const mgl::vec2f mouse_diff = mouse_pos.to_vec2f() - webcam_resize_start_pos;
                webcam_box_size = webcam_box_size_resize_start + mouse_diff;
            }

            webcam_box_size = clamp_keep_aspect_ratio(selected_camera_setup->resolution.to_vec2f(), webcam_box_size);

            if(webcam_box_pos.x < 0.0f)
                webcam_box_pos.x = 0.0f;
            else if(webcam_box_pos.x + webcam_box_size.x > screen_inner_size.x)
                webcam_box_pos.x = screen_inner_size.x - webcam_box_size.x;

            if(webcam_box_pos.y < 0.0f)
                webcam_box_pos.y = 0.0f;
            else if(webcam_box_pos.y + webcam_box_size.y > screen_inner_size.y)
                webcam_box_pos.y = screen_inner_size.y - webcam_box_size.y;

            if(webcam_box_size.x < webcam_box_min_size.x)
                webcam_box_size.x = webcam_box_min_size.x;
            else if(webcam_box_pos.x + webcam_box_size.x > screen_inner_size.x)
                webcam_box_size.x = screen_inner_size.x - webcam_box_pos.x;

            //webcam_box_size = clamp_keep_aspect_ratio(selected_camera->size.to_vec2f(), webcam_box_size);

            if(webcam_box_size.y < webcam_box_min_size.y)
                webcam_box_size.y = webcam_box_min_size.y;
            else if(webcam_box_pos.y + webcam_box_size.y > screen_inner_size.y)
                webcam_box_size.y = screen_inner_size.y - webcam_box_pos.y;

            webcam_box_size = clamp_keep_aspect_ratio(selected_camera_setup->resolution.to_vec2f(), webcam_box_size);

            {
                draw_rectangle_outline(window, pos, size, mgl::Color(255, 0, 0, 255), screen_border);
                mgl::Text screen_text(TR("Screen"), get_theme().camera_setup_font_desc.c_str());
                screen_text.set_position((pos + size * 0.5f - screen_text.get_bounds().size * 0.5f).floor());
                window.draw(screen_text);
            }

            {
                webcam_box_drawn_size = clamp_keep_aspect_ratio(selected_camera_setup->resolution.to_vec2f(), webcam_box_size);
                webcam_box_drawn_pos = (pos + screen_border_size + webcam_box_pos).floor();

                draw_rectangle_outline(window, webcam_box_drawn_pos, webcam_box_drawn_size, mgl::Color(0, 255, 0, 255), screen_border);

                // mgl::Rectangle resize_area(webcam_box_drawn_pos + webcam_box_drawn_size - bounding_box_size*0.5f - screen_border_size*0.5f, bounding_box_size);
                // resize_area.set_color(mgl::Color(0, 0, 255, 255));
                // window.draw(resize_area);

                mgl::Text webcam_text(TR("Webcam"), get_theme().camera_setup_font_desc.c_str());
                webcam_text.set_position((webcam_box_drawn_pos + webcam_box_drawn_size * 0.5f - webcam_text.get_bounds().size * 0.5f).floor());
                window.draw(webcam_text);
            }
        };

        camera_location_widget->event_handler = [this, screen_border_size, bounding_box_size](mgl::Event &event, mgl::Window&, mgl::vec2f, mgl::vec2f) {
            switch(event.type) {
                case mgl::Event::MouseButtonPressed: {
                    if(event.mouse_button.button == mgl::Mouse::Left && webcam_resize_corner == WebcamBoxResizeCorner::NONE) {
                        const mgl::vec2f mouse_button_pos(event.mouse_button.x, event.mouse_button.y);
                        if(mgl::FloatRect(webcam_box_drawn_pos, webcam_box_drawn_size).contains(mouse_button_pos)) {
                            moving_webcam_box = true;
                            webcam_box_grab_offset = mouse_button_pos - webcam_box_drawn_pos;
                        } else {
                            moving_webcam_box = false;
                        }
                    } else if(event.mouse_button.button == mgl::Mouse::Right && !moving_webcam_box) {
                        const mgl::vec2f mouse_button_pos(event.mouse_button.x, event.mouse_button.y);
                        webcam_resize_start_pos = mouse_button_pos;
                        webcam_box_pos_resize_start = webcam_box_pos;
                        webcam_box_size_resize_start = webcam_box_size;
                        webcam_box_grab_offset = mouse_button_pos - webcam_box_drawn_pos;

                        /*if(mgl::FloatRect(webcam_box_drawn_pos - bounding_box_size*0.5f, bounding_box_size).contains(mouse_button_pos)) {
                            webcam_resize_corner = WebcamBoxResizeCorner::TOP_LEFT;
                            fprintf(stderr, "top left\n");
                        } else if(mgl::FloatRect(webcam_box_drawn_pos + mgl::vec2f(webcam_box_drawn_size.x, 0.0f) - bounding_box_size*0.5f, bounding_box_size).contains(mouse_button_pos)) {
                            webcam_resize_corner = WebcamBoxResizeCorner::TOP_RIGHT;
                            fprintf(stderr, "top right\n");
                        } else if(mgl::FloatRect(webcam_box_drawn_pos + mgl::vec2f(0.0f, webcam_box_drawn_size.y) - bounding_box_size*0.5f, bounding_box_size).contains(mouse_button_pos)) {
                            webcam_resize_corner = WebcamBoxResizeCorner::BOTTOM_LEFT;
                            fprintf(stderr, "bottom left\n");
                        } else */if(mgl::FloatRect(webcam_box_drawn_pos + webcam_box_drawn_size - bounding_box_size*0.5f - screen_border_size*0.5f, bounding_box_size).contains(mouse_button_pos)) {
                            webcam_resize_corner = WebcamBoxResizeCorner::BOTTOM_RIGHT;
                        } else {
                            webcam_resize_corner = WebcamBoxResizeCorner::NONE;
                        }
                    }
                    break;
                }
                case mgl::Event::MouseButtonReleased: {
                    if(event.mouse_button.button == mgl::Mouse::Left && webcam_resize_corner == WebcamBoxResizeCorner::NONE) {
                        moving_webcam_box = false;
                    } else if(event.mouse_button.button == mgl::Mouse::Right && !moving_webcam_box) {
                        webcam_resize_corner = WebcamBoxResizeCorner::NONE;
                    }
                    break;
                }
                default: {
                    break;
                }
            }
            return true;
        };

        return camera_location_widget;
    }

    std::unique_ptr<CheckBox> SettingsPage::create_flip_camera_checkbox() {
        auto flip_camera_horizontally_checkbox = std::make_unique<CheckBox>(get_theme().body_font_desc.c_str(), TR("Flip camera horizontally"));
        flip_camera_horizontally_checkbox_ptr = flip_camera_horizontally_checkbox.get();
        return flip_camera_horizontally_checkbox;
    }

    std::unique_ptr<List> SettingsPage::create_webcam_body() {
        auto body_list = std::make_unique<List>(List::Orientation::VERTICAL);
        webcam_body_list_ptr = body_list.get();
        body_list->set_visible(false);
        body_list->add_widget(create_webcam_location_widget());
        body_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("* Right click in the bottom right corner to resize the webcam"), get_color_theme().text_color));
        body_list->add_widget(create_flip_camera_checkbox());
        body_list->add_widget(create_webcam_video_setup_list());
        return body_list;
    }

    std::unique_ptr<Widget> SettingsPage::create_webcam_section() {
        auto ll = std::make_unique<List>(List::Orientation::VERTICAL);
        ll->add_widget(create_webcam_sources());
        ll->add_widget(create_webcam_body());
        return std::make_unique<Subsection>(TR("Webcam"), std::move(ll), mgl::vec2f(settings_scrollable_page_ptr->get_inner_size().x, 0.0f));
    }

    static bool audio_device_is_output(const std::string &audio_device_id) {
        if(audio_device_id == "default_output" || ends_with(audio_device_id, ".monitor"))
            return true;
#ifdef _WIN32
        // WASAPI render endpoints use "{0.0.0." and capture endpoints "{0.0.1.".
        if(starts_with(audio_device_id, "{0.0.0."))
            return true;
#endif
        return false;
    }

    // SourisGSR: ComboBox sizes to its longest item, so long device descriptions
    // (e.g. outputs) overflow the audio row and push the remove button out.
    // Truncate display text only; ids used for save/CLI stay intact.
    static std::string souris_shorten_combo_text(std::string s) {
        constexpr size_t MAX_COMBO_CHARS = 42;
        if(s.size() > MAX_COMBO_CHARS)
            s.replace(MAX_COMBO_CHARS - 1, std::string::npos, "…");
        return s;
    }

    std::unique_ptr<ComboBox> SettingsPage::create_audio_device_selection_combobox(AudioDeviceType device_type) {
        auto audio_device_box = std::make_unique<ComboBox>(get_theme().body_font_desc.c_str());
        for(const auto &audio_device : audio_devices) {
            const bool device_is_output = audio_device_is_output(audio_device.name);
            if((device_type == AudioDeviceType::OUTPUT && device_is_output) || (device_type == AudioDeviceType::INPUT && !device_is_output)) {
                std::string description = audio_device.description;
                if(starts_with(description, "Monitor of "))
                    description.erase(0, 11);
                audio_device_box->add_item(souris_shorten_combo_text(description), audio_device.name);
            }
        }
        return audio_device_box;
    }

    static void set_application_audio_options_visible(Subsection *audio_track_subsection, bool visible, const GsrInfo &gsr_info) {
        if(!gsr_info.system_info.supports_app_audio)
            visible = false;

        List *audio_track_items_list = dynamic_cast<List*>(audio_track_subsection->get_inner_widget());

        List *buttons_list = dynamic_cast<List*>(audio_track_items_list->get_child_widget_by_index(1));
        Button *add_application_audio_button = dynamic_cast<Button*>(buttons_list->get_child_widget_by_index(2));
        add_application_audio_button->set_visible(visible);

        CheckBox *invert_app_audio_checkbox = dynamic_cast<CheckBox*>(audio_track_items_list->get_child_widget_by_index(3));
        invert_app_audio_checkbox->set_visible(visible);

        List *custom_audio_track_name_list_ptr = dynamic_cast<List*>(audio_track_items_list->get_child_widget_by_index(5));
        custom_audio_track_name_list_ptr->set_visible(visible);
    }

    static void set_application_audio_options_visible(List *audio_track_section_list_ptr, bool visible, const GsrInfo &gsr_info) {
        audio_track_section_list_ptr->for_each_child_widget([visible, &gsr_info](std::unique_ptr<Widget> &widget) {
            Subsection *audio_track_subsection = dynamic_cast<Subsection*>(widget.get());
            set_application_audio_options_visible(audio_track_subsection, visible, gsr_info);
            return true;
        });
    }

    std::unique_ptr<Button> SettingsPage::create_remove_audio_device_button(List *audio_input_list_ptr, List *audio_device_list_ptr) {
        auto remove_audio_track_button = std::make_unique<Button>(get_theme().body_font_desc.c_str(), "", mgl::vec2f(0.0f, 0.0f), mgl::Color(0, 0, 0, 0));
        remove_audio_track_button->set_icon(&get_theme().trash_texture);
        remove_audio_track_button->set_icon_padding_scale(0.75f);
        remove_audio_track_button->on_click = [this, audio_input_list_ptr, audio_device_list_ptr]() {
            audio_input_list_ptr->remove_widget(audio_device_list_ptr);
            update_application_audio_warning_visibility();
        };
        return remove_audio_track_button;
    }

    std::unique_ptr<List> SettingsPage::create_audio_device(AudioDeviceType device_type, List *audio_input_list_ptr) {
        auto card = std::make_unique<List>(List::Orientation::VERTICAL);
        card->userdata = (void*)(uintptr_t)AudioTrackType::DEVICE;
        card->set_spacing(0.005f);

        auto header_row = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        header_row->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), device_type == AudioDeviceType::OUTPUT ? TR("Audio de Salida (Juego / Sistema):") : TR("Micrófono / Entrada de Voz:        "), get_color_theme().text_color));
        auto audio_device_box = create_audio_device_selection_combobox(device_type);
        ComboBox *audio_device_box_ptr = audio_device_box.get();
        header_row->add_widget(std::move(audio_device_box));
        header_row->add_widget(create_remove_audio_device_button(audio_input_list_ptr, card.get()));
        card->add_widget(std::move(header_row));

        auto vol_row = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        vol_row->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("  Volumen de Grabación: "), get_color_theme().text_color));
        auto vol_slider = souris_make_vol_slider(this, device_type == AudioDeviceType::OUTPUT ? MeterSourceType::OUTPUT : MeterSourceType::INPUT, device_type == AudioDeviceType::OUTPUT ? 1 : 0);
        Slider *vol_slider_ptr = vol_slider.get();
        // Per-device VU meter: follow the selected endpoint, not just the default one.
        vol_slider_ptr->set_meter_device_id(std::string(audio_device_box_ptr->get_selected_id()));
        audio_device_box_ptr->on_selection_changed = [vol_slider_ptr](std::string_view, std::string_view id) {
            if(vol_slider_ptr)
                vol_slider_ptr->set_meter_device_id(std::string(id));
        };
        vol_row->add_widget(std::move(vol_slider));
        card->add_widget(std::move(vol_row));

        return card;
    }

    std::unique_ptr<Button> SettingsPage::create_add_audio_track_button() {
        auto button = std::make_unique<Button>(get_theme().body_font_desc.c_str(), TR("Add audio track"), mgl::vec2f(0.0f, 0.0f), mgl::Color(0, 0, 0, 120));
        button->on_click = [this]() {
            audio_track_section_list_ptr->add_widget(create_audio_track_section(audio_section_ptr));
        };
        button->set_visible(type != Type::STREAM);
        return button;
    }

    void SettingsPage::update_application_audio_warning_visibility() {
        audio_track_section_list_ptr->for_each_child_widget([](std::unique_ptr<Widget> &child_widget) {
            Subsection *audio_subsection = dynamic_cast<Subsection*>(child_widget.get());
            List *audio_track_section_items_list_ptr = dynamic_cast<List*>(audio_subsection->get_inner_widget());
            List *audio_input_list_ptr = dynamic_cast<List*>(audio_track_section_items_list_ptr->get_child_widget_by_index(2));
            CheckBox *application_audio_invert_checkbox_ptr = dynamic_cast<CheckBox*>(audio_track_section_items_list_ptr->get_child_widget_by_index(3));
            List *application_audio_warning_list_ptr = dynamic_cast<List*>(audio_track_section_items_list_ptr->get_child_widget_by_index(4));

            int num_output_devices = 0;
            int num_application_audio = 0;

            audio_input_list_ptr->for_each_child_widget([&num_output_devices, &num_application_audio](std::unique_ptr<Widget> &child_widget){
                List *audio_track_line = dynamic_cast<List*>(child_widget.get());
                const AudioTrackType audio_track_type = (AudioTrackType)(uintptr_t)audio_track_line->userdata;
                switch(audio_track_type) {
                    case AudioTrackType::DEVICE: {
                        ComboBox *cb = find_combobox_in_widget(audio_track_line);
                        const bool is_output_device = cb && audio_device_is_output(std::string(cb->get_selected_id()));
                        if(is_output_device)
                            num_output_devices++;
                        break;
                    }
                    case AudioTrackType::APPLICATION:
                    case AudioTrackType::APPLICATION_CUSTOM: {
                        num_application_audio++;
                        break;
                    }
                }
                return true;
            });

            application_audio_warning_list_ptr->set_visible(num_output_devices > 0 && (num_application_audio > 0 || application_audio_invert_checkbox_ptr->is_checked()));
            return true;
        });
    }

    std::unique_ptr<Button> SettingsPage::create_add_audio_output_device_button(List *audio_input_list_ptr) {
        auto button = std::make_unique<Button>(get_theme().body_font_desc.c_str(), TR("Add output device"), mgl::vec2f(0.0f, 0.0f), mgl::Color(0, 0, 0, 120));
        button->on_click = [this, audio_input_list_ptr]() {
            audio_devices = get_audio_devices();
            audio_input_list_ptr->add_widget(create_audio_device(AudioDeviceType::OUTPUT, audio_input_list_ptr));
            update_application_audio_warning_visibility();
        };
        return button;
    }

    std::unique_ptr<Button> SettingsPage::create_add_audio_input_device_button(List *audio_input_list_ptr) {
        auto button = std::make_unique<Button>(get_theme().body_font_desc.c_str(), TR("Add input device"), mgl::vec2f(0.0f, 0.0f), mgl::Color(0, 0, 0, 120));
        button->on_click = [this, audio_input_list_ptr]() {
            audio_devices = get_audio_devices();
            audio_input_list_ptr->add_widget(create_audio_device(AudioDeviceType::INPUT, audio_input_list_ptr));
        };
        return button;
    }

    std::unique_ptr<ComboBox> SettingsPage::create_application_audio_selection_combobox(List *application_audio_row) {
        auto audio_device_box = std::make_unique<ComboBox>(get_theme().body_font_desc.c_str());
        ComboBox *audio_device_box_ptr = audio_device_box.get();
        for(const auto &app_audio : application_audio) {
            audio_device_box->add_item(app_audio, app_audio);
        }
        audio_device_box->add_item(TR("Custom..."), custom_app_audio_tag);

        audio_device_box->on_selection_changed = [application_audio_row, audio_device_box_ptr](std::string_view, std::string_view id) {
            if(id == custom_app_audio_tag) {
                application_audio_row->userdata = (void*)(uintptr_t)AudioTrackType::APPLICATION_CUSTOM;
                auto custom_app_audio_entry = std::make_unique<Entry>(get_theme().body_font_desc.c_str(), "", (int)(2.0f*mgl::Text::get_font_size_from_font_description(get_theme().body_font_desc.c_str()) * 10.0f));
                application_audio_row->replace_widget(audio_device_box_ptr, std::move(custom_app_audio_entry));
            }
        };

        return audio_device_box;
    }

    std::unique_ptr<List> SettingsPage::create_application_audio(List *audio_input_list_ptr) {
        auto card = std::make_unique<List>(List::Orientation::VERTICAL);
        card->userdata = (void*)(uintptr_t)AudioTrackType::APPLICATION;
        card->set_spacing(0.005f);

        auto header_row = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        header_row->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Audio de Aplicación / Juego:      "), get_color_theme().text_color));
        header_row->add_widget(create_application_audio_selection_combobox(card.get()));
        header_row->add_widget(create_remove_audio_device_button(audio_input_list_ptr, card.get()));
        card->add_widget(std::move(header_row));

        auto vol_row = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        vol_row->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("  Volumen de Grabación: "), get_color_theme().text_color));
        vol_row->add_widget(souris_make_vol_slider(this, MeterSourceType::OUTPUT, 2));
        card->add_widget(std::move(vol_row));

        return card;
    }

    std::unique_ptr<List> SettingsPage::create_custom_application_audio(List *audio_input_list_ptr) {
        auto card = std::make_unique<List>(List::Orientation::VERTICAL);
        card->userdata = (void*)(uintptr_t)AudioTrackType::APPLICATION_CUSTOM;
        card->set_spacing(0.005f);

        auto header_row = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        header_row->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Audio de Aplicación (Personalizada):"), get_color_theme().text_color));
        header_row->add_widget(std::make_unique<Entry>(get_theme().body_font_desc.c_str(), "", (int)(2.0f*mgl::Text::get_font_size_from_font_description(get_theme().body_font_desc.c_str()) * 10.0f)));
        header_row->add_widget(create_remove_audio_device_button(audio_input_list_ptr, card.get()));
        card->add_widget(std::move(header_row));

        auto vol_row = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        vol_row->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("  Volumen de Grabación: "), get_color_theme().text_color));
        vol_row->add_widget(souris_make_vol_slider(this, MeterSourceType::OUTPUT, 2));
        card->add_widget(std::move(vol_row));

        return card;
    }

    std::unique_ptr<Button> SettingsPage::create_add_application_audio_button(List *audio_input_list_ptr) {
        auto add_audio_track_button = std::make_unique<Button>(get_theme().body_font_desc.c_str(), TR("Add application audio"), mgl::vec2f(0.0f, 0.0f), mgl::Color(0, 0, 0, 120));
        add_audio_track_button->on_click = [this, audio_input_list_ptr]() {
            application_audio = get_application_audio();
            if(application_audio.empty())
                audio_input_list_ptr->add_widget(create_custom_application_audio(audio_input_list_ptr));
            else
                audio_input_list_ptr->add_widget(create_application_audio(audio_input_list_ptr));

            update_application_audio_warning_visibility();
        };
        return add_audio_track_button;
    }

    std::unique_ptr<List> SettingsPage::create_add_audio_buttons(List *audio_input_list_ptr) {
        auto list = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        list->add_widget(create_add_audio_output_device_button(audio_input_list_ptr));
        list->add_widget(create_add_audio_input_device_button(audio_input_list_ptr));
        list->add_widget(create_add_application_audio_button(audio_input_list_ptr));
        return list;
    }

    std::unique_ptr<List> SettingsPage::create_audio_input_section() {
        auto list = std::make_unique<List>(List::Orientation::VERTICAL);
        //list->add_widget(create_audio_device(list.get())); // Add default_output by default
        return list;
    }

    std::unique_ptr<CheckBox> SettingsPage::create_application_audio_invert_checkbox() {
        auto application_audio_invert_checkbox = std::make_unique<CheckBox>(get_theme().body_font_desc.c_str(), TR("Record audio from all applications except the selected ones"));
        application_audio_invert_checkbox->set_checked(false);
        application_audio_invert_checkbox->on_changed = [this](bool) {
            update_application_audio_warning_visibility();
        };
        return application_audio_invert_checkbox;
    }

    std::unique_ptr<Widget> SettingsPage::create_application_audio_warning() {
        auto list = std::make_unique<List>(List::Orientation::HORIZONTAL);
        list->set_spacing(0.005f);
        list->set_visible(false);

        const int font_character_size = 2.0f*mgl::Text::get_font_size_from_font_description(get_theme().body_font_desc.c_str());
        list->add_widget(std::make_unique<Image>(&get_theme().warning_texture, mgl::vec2f(font_character_size, font_character_size), Image::ScaleBehavior::SCALE));
        auto label = std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Recording output devices and application audio may record all output audio, which is likely not what you want to do. Remove the output devices."), get_color_theme().text_color);
        label->set_wrap_width(label->get_font_size() * 55);
        list->add_widget(std::move(label));

        return list;
    }

    static void update_audio_track_titles(List *audio_track_section_list_ptr) {
        int index = 0;
        audio_track_section_list_ptr->for_each_child_widget([&index](std::unique_ptr<Widget> &widget) {
            char audio_track_name[32];
            snprintf(audio_track_name, sizeof(audio_track_name), TR("Audio track #%d"), 1 + index);
            ++index;

            Subsection *subsection = dynamic_cast<Subsection*>(widget.get());
            List *subesection_items = dynamic_cast<List*>(subsection->get_inner_widget());
            Label *audio_track_title = dynamic_cast<Label*>(dynamic_cast<List*>(subesection_items->get_child_widget_by_index(0))->get_child_widget_by_index(0));
            audio_track_title->set_text(audio_track_name);
            return true;
        });
    }

    std::unique_ptr<List> SettingsPage::create_audio_track_title_and_remove(Subsection *audio_track_subsection, const char *title) {
        auto list = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        list->add_widget(std::make_unique<Label>(get_theme().title_font_desc.c_str(), title, get_color_theme().text_color));

        auto remove_track_button = std::make_unique<Button>(get_theme().body_font_desc.c_str(), "", mgl::vec2f(0.0f, 0.0f), mgl::Color(0, 0, 0, 0));
        remove_track_button->set_icon(&get_theme().trash_texture);
        remove_track_button->set_icon_padding_scale(0.75f);
        remove_track_button->on_click = [this, audio_track_subsection]() {
            audio_track_section_list_ptr->remove_widget(audio_track_subsection);
            update_audio_track_titles(audio_track_section_list_ptr);
        };
        list->add_widget(std::move(remove_track_button));
        list->set_visible(type != Type::STREAM);
        return list;
    }

    std::unique_ptr<Subsection> SettingsPage::create_audio_track_section(Widget *parent_widget) {
        char audio_track_name[32];
        int child_index = 1 + (int)audio_track_section_list_ptr->get_num_children();
        snprintf(audio_track_name, sizeof(audio_track_name), TR("Audio track #%d"), child_index);

        auto audio_input_section = create_audio_input_section();
        List *audio_input_section_ptr = audio_input_section.get();

        auto list = std::make_unique<List>(List::Orientation::VERTICAL);
        List *list_ptr = list.get();
        auto subsection = std::make_unique<Subsection>("", std::move(std::move(list)), mgl::vec2f(parent_widget->get_inner_size().x, 0.0f));
        subsection->set_bg_color(mgl::Color(35, 40, 44));

        list_ptr->add_widget(create_audio_track_title_and_remove(subsection.get(), audio_track_name));
        list_ptr->add_widget(create_add_audio_buttons(audio_input_section_ptr));
        list_ptr->add_widget(std::move(audio_input_section));
        list_ptr->add_widget(create_application_audio_invert_checkbox());
        list_ptr->add_widget(create_application_audio_warning());
        list_ptr->add_widget(create_audio_track_custom_name_input());

        set_application_audio_options_visible(subsection.get(), view_radio_button_ptr->get_selected_id() == "advanced", *gsr_info);
        return subsection;
    }

    std::unique_ptr<List> SettingsPage::create_audio_track_custom_name_input() {
        auto list = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Track title:"), get_color_theme().text_color));

        auto track_name_entry = std::make_unique<Entry>(get_theme().body_font_desc.c_str(), "", (int)(2.0f*mgl::Text::get_font_size_from_font_description(get_theme().body_font_desc.c_str()) * 20));
        track_name_entry->on_changed = [entry = track_name_entry.get()](std::string_view text) {
            std::string sanitized;
            bool modified = false;
            sanitized.reserve(text.size());
            for(char c : text){
                if(c == '|' || c == '\n')
                    modified = true;
                else
                    sanitized.push_back(c);
            }
            if(modified)
                entry->set_text(sanitized);
        };
        list->add_widget(std::move(track_name_entry));
        return list;
    }

    std::unique_ptr<List> SettingsPage::create_audio_track_section_list() {
        auto list = std::make_unique<List>(List::Orientation::VERTICAL);
        audio_track_section_list_ptr = list.get();
        return list;
    }

    std::unique_ptr<Widget> SettingsPage::create_audio_section() {
        auto audio_device_section_list = std::make_unique<List>(List::Orientation::VERTICAL);
        List *audio_device_section_list_ptr = audio_device_section_list.get();

        auto subsection = std::make_unique<Subsection>(TR("Audio"), std::move(audio_device_section_list), mgl::vec2f(settings_scrollable_page_ptr->get_inner_size().x, 0.0f));
        audio_section_ptr = subsection.get();
        audio_device_section_list_ptr->add_widget(create_add_audio_track_button());
        audio_device_section_list_ptr->add_widget(create_audio_track_section_list());

        // SourisGSR Audio DSP (Limiter & Noise Suppression)
        {
            auto dsp_list = std::make_unique<List>(List::Orientation::VERTICAL);
            dsp_list->set_spacing(0.005f);

            auto limiter_cb = std::make_unique<CheckBox>(get_theme().body_font_desc.c_str(), TR("Limitador Soft-Clip a -1 dBFS (Evita distorsión al amplificar a más de 100%)"));
            limiter_cb->set_checked(true);
            audio_limiter_checkbox_ptr = limiter_cb.get();
            dsp_list->add_widget(std::move(limiter_cb));

            auto denoiser_cb = std::make_unique<CheckBox>(get_theme().body_font_desc.c_str(), TR("Supresión de Ruido de Micrófono (Filtro paso-alto 85Hz + compuerta espectral)"));
            denoiser_cb->set_checked(true);
            mic_noise_suppression_checkbox_ptr = denoiser_cb.get();
            dsp_list->add_widget(std::move(denoiser_cb));

            audio_device_section_list_ptr->add_widget(std::move(dsp_list));
        }

        audio_device_section_list_ptr->add_widget(create_audio_codec());
        return subsection;
    }

    std::unique_ptr<List> SettingsPage::create_video_quality_box() {
        auto list = std::make_unique<List>(List::Orientation::VERTICAL);
        list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Video quality:"), get_color_theme().text_color));

        auto video_quality_box = std::make_unique<ComboBox>(get_theme().body_font_desc.c_str());
        if(type == Type::REPLAY || type == Type::STREAM)
            video_quality_box->add_item(TR("Constant bitrate (Recommended)"), "custom");
        else
            video_quality_box->add_item(TR("Constant bitrate"), "custom");
        video_quality_box->add_item(TR("Medium"), "medium");
        video_quality_box->add_item(TR("High"), "high");
        if(type == Type::REPLAY || type == Type::STREAM)
            video_quality_box->add_item(TR("Very high"), "very_high");
        else
            video_quality_box->add_item(TR("Very high (Recommended)"), "very_high");
        video_quality_box->add_item(TR("Ultra"), "ultra");

        if(type == Type::REPLAY || type == Type::STREAM)
            video_quality_box->set_selected_item("custom");
        else
            video_quality_box->set_selected_item("very_high");

        video_quality_box_ptr = video_quality_box.get();
        list->add_widget(std::move(video_quality_box));

        return list;
    }

    std::unique_ptr<List> SettingsPage::create_video_bitrate_entry() {
        auto list = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        auto video_bitrate_entry = std::make_unique<Entry>(get_theme().body_font_desc.c_str(), "8000", (int)(2.0f*mgl::Text::get_font_size_from_font_description(get_theme().body_font_desc.c_str()) * 5));
        video_bitrate_entry->set_number_mode(true, 1, 500000);
        video_bitrate_entry_ptr = video_bitrate_entry.get();
        list->add_widget(std::move(video_bitrate_entry));

        if(type == Type::STREAM) {
            auto size_mb_label = std::make_unique<Label>(get_theme().body_font_desc.c_str(), "", get_color_theme().text_color);
            Label *size_mb_label_ptr = size_mb_label.get();
            list->add_widget(std::move(size_mb_label));

            video_bitrate_entry_ptr->on_changed = [size_mb_label_ptr](std::string_view text) {
                const double video_bitrate_mbits_per_seconds = (double)sv_to_int<int64_t>(text) / 1024.0;
                char buffer[32];
                snprintf(buffer, sizeof(buffer), "%.2fMbps", video_bitrate_mbits_per_seconds);
                size_mb_label_ptr->set_text(buffer);
            };
        }

        return list;
    }

    std::unique_ptr<List> SettingsPage::create_video_bitrate() {
        auto video_bitrate_list = std::make_unique<List>(List::Orientation::VERTICAL);
        video_bitrate_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Video bitrate (Kbps):"), get_color_theme().text_color));
        video_bitrate_list->add_widget(create_video_bitrate_entry());
        video_bitrate_list_ptr = video_bitrate_list.get();
        return video_bitrate_list;
    }

    std::unique_ptr<ComboBox> SettingsPage::create_color_range_box() {
        auto color_range_box = std::make_unique<ComboBox>(get_theme().body_font_desc.c_str());
        color_range_box->add_item(TR("Limited"), "limited");
        color_range_box->add_item(TR("Full"), "full");
        color_range_box_ptr = color_range_box.get();
        return color_range_box;
    }

    std::unique_ptr<List> SettingsPage::create_color_range() {
        auto color_range_list = std::make_unique<List>(List::Orientation::VERTICAL);
        color_range_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Color range:"), get_color_theme().text_color));
        color_range_list->add_widget(create_color_range_box());
        color_range_list_ptr = color_range_list.get();
        return color_range_list;
    }

    std::unique_ptr<ComboBox> SettingsPage::create_color_compression_box() {
        auto color_compression_box = std::make_unique<ComboBox>(get_theme().body_font_desc.c_str());
        color_compression_box->add_item(std::string(TR("Yes")) + " (Y'UV 4:2:0)", "yuv420");
        color_compression_box->add_item(std::string(TR("No")) + " (Y'UV 4:4:4)", "yuv444");
        color_compression_box_ptr = color_compression_box.get();
        return color_compression_box;
    }

    std::unique_ptr<List> SettingsPage::create_color_compression() {
        auto color_compression_list = std::make_unique<List>(List::Orientation::VERTICAL);
        color_compression_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Compress colors?"), get_color_theme().text_color));
        color_compression_list->add_widget(create_color_compression_box());
        color_compression_list_ptr = color_compression_list.get();
        return color_compression_list;
    }

    std::unique_ptr<List> SettingsPage::create_video_quality_section() {
        auto quality_list = std::make_unique<List>(List::Orientation::HORIZONTAL);
        quality_list->add_widget(create_video_quality_box());
        quality_list->add_widget(create_video_bitrate());
        quality_list->add_widget(create_color_range());
        quality_list->add_widget(create_color_compression());
        return quality_list;
    }

    std::unique_ptr<ComboBox> SettingsPage::create_video_codec_box() {
        auto video_codec_box = std::make_unique<ComboBox>(get_theme().body_font_desc.c_str());
        // TODO: Show options not supported but disable them.
        // TODO: Show error if no encoders are supported.
        // TODO: Show warning (once) if only software encoder is available.
        video_codec_box->add_item(TR("Auto (Recommended)"), "auto");
        if(gsr_info->supported_video_codecs.h264)
            video_codec_box->add_item(TR("H264"), "h264");
        if(gsr_info->supported_video_codecs.hevc)
            video_codec_box->add_item(TR("HEVC"), "hevc");
        if(gsr_info->supported_video_codecs.hevc_10bit)
            video_codec_box->add_item(TR("HEVC (10 bit, reduces banding)"), "hevc_10bit");
        if(gsr_info->supported_video_codecs.hevc_hdr)
            video_codec_box->add_item(TR("HEVC (HDR)"), "hevc_hdr");
        if(gsr_info->supported_video_codecs.av1)
            video_codec_box->add_item(TR("AV1"), "av1");
        if(gsr_info->supported_video_codecs.av1_10bit)
            video_codec_box->add_item(TR("AV1 (10 bit, reduces banding)"), "av1_10bit");
        if(gsr_info->supported_video_codecs.av1_hdr)
            video_codec_box->add_item(TR("AV1 (HDR)"), "av1_hdr");
        if(gsr_info->supported_video_codecs.vp8)
            video_codec_box->add_item(TR("VP8"), "vp8");
        if(gsr_info->supported_video_codecs.vp9)
            video_codec_box->add_item(TR("VP9"), "vp9");
        if(gsr_info->supported_video_codecs.h264_software)
            video_codec_box->add_item(TR("H264 Software Encoder (Slow, not recommended)"), "h264_software");
        video_codec_box_ptr = video_codec_box.get();
        return video_codec_box;
    }

    std::unique_ptr<List> SettingsPage::create_video_codec() {
        auto video_codec_list = std::make_unique<List>(List::Orientation::VERTICAL);
        video_codec_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Video codec:"), get_color_theme().text_color));
        video_codec_list->add_widget(create_video_codec_box());
        video_codec_ptr = video_codec_list.get();
        return video_codec_list;
    }

    std::unique_ptr<ComboBox> SettingsPage::create_audio_codec_box() {
        auto audio_codec_box = std::make_unique<ComboBox>(get_theme().body_font_desc.c_str());
        audio_codec_box->add_item(TR("Opus (Recommended)"), "opus");
        audio_codec_box->add_item(TR("AAC"), "aac");
        audio_codec_box_ptr = audio_codec_box.get();
        return audio_codec_box;
    }

    std::unique_ptr<List> SettingsPage::create_audio_codec() {
        auto audio_codec_list = std::make_unique<List>(List::Orientation::VERTICAL);
        audio_codec_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Audio codec:"), get_color_theme().text_color));
        audio_codec_list->add_widget(create_audio_codec_box());
        audio_codec_ptr = audio_codec_list.get();
        return audio_codec_list;
    }

    std::unique_ptr<Entry> SettingsPage::create_framerate_entry() {
        auto framerate_entry = std::make_unique<Entry>(get_theme().body_font_desc.c_str(), "60", (int)(2.0f*mgl::Text::get_font_size_from_font_description(get_theme().body_font_desc.c_str()) * 3));
        framerate_entry->set_number_mode(true, 1, 500);
        framerate_entry_ptr = framerate_entry.get();
        return framerate_entry;
    }

    std::unique_ptr<List> SettingsPage::create_framerate() {
        auto framerate_list = std::make_unique<List>(List::Orientation::VERTICAL);
        framerate_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Frame rate:"), get_color_theme().text_color));
        framerate_list->add_widget(create_framerate_entry());
        return framerate_list;
    }

    std::unique_ptr<ComboBox> SettingsPage::create_framerate_mode_box() {
        auto framerate_mode_box = std::make_unique<ComboBox>(get_theme().body_font_desc.c_str());
#ifdef _WIN32
        framerate_mode_box->add_item(TR("Auto (Constant on Windows)"), "auto");
#else
        framerate_mode_box->add_item(TR("Auto (Recommended)"), "auto");
#endif
        framerate_mode_box->add_item(TR("Constant"), "cfr");
        framerate_mode_box->add_item(TR("Variable"), "vfr");
        framerate_mode_box->add_item(TR("Sync to content (Desktop portal capture)"), "content");
        framerate_mode_box_ptr = framerate_mode_box.get();
        return framerate_mode_box;
    }

    std::unique_ptr<List> SettingsPage::create_framerate_mode() {
        auto framerate_mode_list = std::make_unique<List>(List::Orientation::VERTICAL);
        framerate_mode_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Frame rate mode:"), get_color_theme().text_color));
        framerate_mode_list->add_widget(create_framerate_mode_box());
        framerate_mode_list_ptr = framerate_mode_list.get();
        return framerate_mode_list;
    }

    std::unique_ptr<List> SettingsPage::create_framerate_section() {
        auto framerate_info_list = std::make_unique<List>(List::Orientation::HORIZONTAL);
        framerate_info_list->add_widget(create_framerate());
        framerate_info_list->add_widget(create_framerate_mode());
        return framerate_info_list;
    }
    
    std::unique_ptr<Widget> SettingsPage::create_record_cursor_section() {
        auto record_cursor_checkbox = std::make_unique<CheckBox>(get_theme().body_font_desc.c_str(), TR("Record cursor"));
        record_cursor_checkbox->set_checked(true);
        record_cursor_checkbox_ptr = record_cursor_checkbox.get();
        return record_cursor_checkbox;
    }

    std::unique_ptr<Widget> SettingsPage::create_enable_vulkan_video_encoding_section() {
        auto list = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        vulkan_video_list_ptr = list.get();

        auto enable_vulkan_checkbox = std::make_unique<CheckBox>(get_theme().body_font_desc.c_str(), TR("Enable vulkan video encoding (experimental)"));
        enable_vulkan_checkbox_ptr = enable_vulkan_checkbox.get();

        list->add_widget(std::move(enable_vulkan_checkbox));

        auto info = std::make_unique<Image>(&get_theme().question_mark_texture, enable_vulkan_checkbox_ptr->get_size(), Image::ScaleBehavior::SCALE);
        info->set_tooltip_text(
            TR("Use vulkan video encoding instead of VAAPI/NVENC.\n"
               "Enabling this may result in better game performance while recording, especially on NVIDIA.\n"
               "Note that this option is experimental. There may be GPU driver issues that causes issues when this is enabled.")
        );
        Image *info_ptr = info.get();
        info->on_mouse_move = [info_ptr](bool inside) {
            if(inside)
                set_current_tooltip(info_ptr);
            else
                remove_as_current_tooltip(info_ptr);
        };
        list->add_widget(std::move(info));

        return list;
    }

    std::unique_ptr<Widget> SettingsPage::create_video_section() {
        auto video_section_list = std::make_unique<List>(List::Orientation::VERTICAL);
        video_section_list->add_widget(create_video_quality_section());
        video_section_list->add_widget(create_video_codec());
        video_section_list->add_widget(create_framerate_section());
        video_section_list->add_widget(create_record_cursor_section());
        video_section_list->add_widget(create_enable_vulkan_video_encoding_section());
        return std::make_unique<Subsection>(TR("Video"), std::move(video_section_list), mgl::vec2f(settings_scrollable_page_ptr->get_inner_size().x, 0.0f));
    }

    std::unique_ptr<Widget> SettingsPage::create_settings() {
        auto page_list = std::make_unique<List>(List::Orientation::VERTICAL);
        page_list->set_spacing(0.018f);
        page_list->add_widget(create_view_radio_button());
        auto scrollable_page = std::make_unique<ScrollablePage>(content_page_ptr->get_inner_size() - mgl::vec2f(0.0f, page_list->get_size().y + 0.018f * get_theme().window_height));
        settings_scrollable_page_ptr = scrollable_page.get();
        page_list->add_widget(std::move(scrollable_page));

        auto settings_list = std::make_unique<List>(List::Orientation::VERTICAL);
        settings_list->set_spacing(0.018f);
        settings_list->add_widget(create_capture_target_section());
        settings_list->add_widget(create_webcam_section());
        settings_list->add_widget(create_audio_section());
        settings_list->add_widget(create_video_section());
        settings_list_ptr = settings_list.get();
        settings_scrollable_page_ptr->add_widget(std::move(settings_list));
        return page_list;
    }

    void SettingsPage::add_widgets() {
        content_page_ptr->add_widget(create_settings());

        record_area_box_ptr->on_selection_changed = [this](std::string_view, std::string_view id) {
            const bool focused_selected = id == "focused";
            const bool portal_selected = id == "portal";
            if(area_size_list_ptr)
                area_size_list_ptr->set_visible(focused_selected);
            if(video_resolution_list_ptr)
                video_resolution_list_ptr->set_visible(!focused_selected && change_video_resolution_checkbox_ptr && change_video_resolution_checkbox_ptr->is_checked());
            if(change_video_resolution_checkbox_ptr)
                change_video_resolution_checkbox_ptr->set_visible(!focused_selected);
            if(portal_controls_row_ptr)
                portal_controls_row_ptr->set_visible(portal_selected);
            if(reset_portal_selection_list_ptr)
                reset_portal_selection_list_ptr->set_visible(portal_selected);
            return true;
        };

        change_video_resolution_checkbox_ptr->on_changed = [this](bool checked) {
            const bool focused_selected = record_area_box_ptr->get_selected_id() == "focused";
            video_resolution_list_ptr->set_visible(!focused_selected && checked);
            if(video_resolution_preset_box_ptr) {
                if(!checked)
                    video_resolution_preset_box_ptr->set_selected_item("native", false);
                else if(video_resolution_preset_box_ptr->get_selected_id() == "native")
                    video_resolution_preset_box_ptr->set_selected_item("custom", false);
            }
        };

        // Keep the resolution preset in sync when the user types a custom
        // width/height while "Change video resolution" is checked.
        const auto sync_resolution_preset = [this]() {
            if(!video_resolution_preset_box_ptr || !video_width_entry_ptr || !video_height_entry_ptr)
                return;
            const int32_t width = sv_to_int<int32_t>(video_width_entry_ptr->get_text());
            const int32_t height = sv_to_int<int32_t>(video_height_entry_ptr->get_text());
            if(width == 3840 && height == 2160)
                video_resolution_preset_box_ptr->set_selected_item("3840x2160", false);
            else if(width == 2560 && height == 1440)
                video_resolution_preset_box_ptr->set_selected_item("2560x1440", false);
            else if(width == 1920 && height == 1080)
                video_resolution_preset_box_ptr->set_selected_item("1920x1080", false);
            else if(width == 1600 && height == 900)
                video_resolution_preset_box_ptr->set_selected_item("1600x900", false);
            else if(width == 1280 && height == 720)
                video_resolution_preset_box_ptr->set_selected_item("1280x720", false);
            else
                video_resolution_preset_box_ptr->set_selected_item("custom", false);
        };
        video_width_entry_ptr->on_changed = [sync_resolution_preset](std::string_view) { sync_resolution_preset(); };
        video_height_entry_ptr->on_changed = [sync_resolution_preset](std::string_view) { sync_resolution_preset(); };

        video_quality_box_ptr->on_selection_changed = [this](std::string_view, std::string_view id) {
            const bool custom_selected = id == "custom";
            video_bitrate_list_ptr->set_visible(custom_selected);

            if(estimated_file_size_ptr)
                estimated_file_size_ptr->set_visible(custom_selected);

            return true;
        };
        video_quality_box_ptr->on_selection_changed("", video_quality_box_ptr->get_selected_id());

        if(!capture_options.monitors.empty())
            record_area_box_ptr->set_selected_item("focused_monitor");
        else if(capture_options.portal)
            record_area_box_ptr->set_selected_item("portal");
        else if(capture_options.window)
            record_area_box_ptr->set_selected_item("window");
        else
            record_area_box_ptr->on_selection_changed("", "");
    }

    void SettingsPage::add_page_specific_widgets() {
        switch(type) {
            case Type::REPLAY:
                add_replay_widgets();
                break;
            case Type::RECORD:
                add_record_widgets();
                break;
            case Type::STREAM:
                add_stream_widgets();
                break;
        }
    }

    std::unique_ptr<List> SettingsPage::create_save_directory(const char *label) {
        auto save_directory_list = std::make_unique<List>(List::Orientation::VERTICAL);
        save_directory_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), label, get_color_theme().text_color));
        auto save_directory_button = create_directory_button(page_stack, get_videos_dir(), TR("Settings"));
        save_directory_button_ptr = save_directory_button.get();
        save_directory_list->add_widget(std::move(save_directory_button));
        return save_directory_list;
    }

    std::unique_ptr<ComboBox> SettingsPage::create_container_box() {
        auto container_box = std::make_unique<ComboBox>(get_theme().body_font_desc.c_str());
        container_box->add_item("mp4", "mp4");
        container_box->add_item("mkv", "matroska");
        container_box->add_item("flv", "flv");
        container_box->add_item("mov", "mov");
        container_box_ptr = container_box.get();
        return container_box;
    }

    std::unique_ptr<List> SettingsPage::create_container_section() {
        auto container_list = std::make_unique<List>(List::Orientation::VERTICAL);
        container_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Container:"), get_color_theme().text_color));
        container_list->add_widget(create_container_box());
        return container_list;
    }

    std::unique_ptr<ComboBox> SettingsPage::create_replay_time_preset_box() {
        auto box = std::make_unique<ComboBox>(get_theme().body_font_desc.c_str());
        box->add_item(TR("15 segundos"), "15");
        box->add_item(TR("30 segundos"), "30");
        box->add_item(TR("45 segundos"), "45");
        box->add_item(TR("1 minuto"), "60");
        box->add_item(TR("2 minutos"), "120");
        box->add_item(TR("3 minutos"), "180");
        box->add_item(TR("5 minutos"), "300");
        box->add_item(TR("10 minutos"), "600");
        box->add_item(TR("15 minutos"), "900");
        box->add_item(TR("20 minutos"), "1200");
        box->add_item(TR("Personalizado..."), "custom");
        replay_time_preset_box_ptr = box.get();

        box->on_selection_changed = [this](std::string_view, std::string_view id) {
            if(!replay_time_entry_ptr) return;
            if(id != "custom") {
                replay_time_entry_ptr->set_text(std::string(id));
                update_replay_time_text();
            }
        };

        return box;
    }

    std::unique_ptr<List> SettingsPage::create_replay_time_entry() {
        auto list = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        list->set_spacing(0.01f);

        auto replay_time_entry = std::make_unique<Entry>(get_theme().body_font_desc.c_str(), "60", 2.0f*mgl::Text::get_font_size_from_font_description(get_theme().body_font_desc.c_str()) * 4);
        replay_time_entry->set_number_mode(true, 1, 86400);
        replay_time_entry_ptr = replay_time_entry.get();

        replay_time_entry_ptr->on_changed = [this](std::string_view text) {
            update_replay_time_text();
            if(!replay_time_preset_box_ptr) return;
            int sec = sv_to_int<int>(text);
            if(sec == 15 || sec == 30 || sec == 45 || sec == 60 || sec == 120 || sec == 180 || sec == 300 || sec == 600 || sec == 900 || sec == 1200) {
                replay_time_preset_box_ptr->set_selected_item(std::to_string(sec), false);
            } else {
                replay_time_preset_box_ptr->set_selected_item("custom", false);
            }
        };

        list->add_widget(std::move(replay_time_entry));

        auto replay_time_label = std::make_unique<Label>(get_theme().body_font_desc.c_str(), "00h:01m:00s", get_color_theme().text_color);
        replay_time_label_ptr = replay_time_label.get();
        list->add_widget(std::move(replay_time_label));

        return list;
    }

    std::unique_ptr<List> SettingsPage::create_replay_time() {
        auto replay_time_list = std::make_unique<List>(List::Orientation::VERTICAL);
        replay_time_list->set_spacing(0.005f);
        replay_time_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Duración del Clip de Repetición Instantánea:"), get_color_theme().text_color));

        auto row = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        row->set_spacing(0.015f);
        row->add_widget(create_replay_time_preset_box());
        row->add_widget(create_replay_time_entry());

        replay_time_list->add_widget(std::move(row));
        return replay_time_list;
    }

    std::unique_ptr<List> SettingsPage::create_replay_storage() {
        auto list = std::make_unique<List>(List::Orientation::VERTICAL);
        list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Where should temporary replay data be stored?"), get_color_theme().text_color));
        auto replay_storage_button = std::make_unique<RadioButton>(get_theme().body_font_desc.c_str(), RadioButton::Orientation::HORIZONTAL);
        replay_storage_button_ptr = replay_storage_button.get();
        replay_storage_button->add_item(TR("RAM"), "ram");
        replay_storage_button->add_item(TR("Disk (Not recommended on SSDs)"), "disk");

        replay_storage_button->on_selection_changed = [this](std::string_view, std::string_view id) {
            update_estimated_replay_file_size(id);
            return true;
        };

        list->add_widget(std::move(replay_storage_button));
        return list;
    }

    std::unique_ptr<RadioButton> SettingsPage::create_start_replay_automatically() {
        auto radiobutton = std::make_unique<RadioButton>(get_theme().body_font_desc.c_str(), RadioButton::Orientation::VERTICAL);
        radiobutton->add_item(TR("Don't turn on replay automatically"), "dont_turn_on_automatically");
        radiobutton->add_item(TR("Turn on replay when this program starts"), "turn_on_at_system_startup");
        radiobutton->add_item(TR("Turn on replay when starting a game"), "turn_on_at_game_launch");
        turn_on_replay_automatically_mode_ptr = radiobutton.get();
        return radiobutton;
    }

    std::unique_ptr<Widget> SettingsPage::create_start_replay_automatically_section() {
        auto list = std::make_unique<List>(List::Orientation::VERTICAL);
        list->add_widget(create_start_replay_automatically());

        auto checkbox = std::make_unique<CheckBox>(get_theme().body_font_desc.c_str(), TR("Only turn on replay if a power supply is connected"));
        replay_power_supply_checkbox_ptr = checkbox.get();
        list->add_widget(std::move(checkbox));

        return list;
    }

    std::unique_ptr<CheckBox> SettingsPage::create_restart_replay_on_save() {
        auto checkbox = std::make_unique<CheckBox>(get_theme().body_font_desc.c_str(), TR("Restart replay on save"));
        restart_replay_on_save = checkbox.get();
        return checkbox;
    }

    std::unique_ptr<CheckBox> SettingsPage::create_ask_capture_source_on_start() {
        auto checkbox = std::make_unique<CheckBox>(get_theme().body_font_desc.c_str(), TR("Preguntar pantalla/ventana al activar Instant Replay"));
        ask_capture_source_on_start_ptr = checkbox.get();
        return checkbox;
    }

    std::unique_ptr<Label> SettingsPage::create_estimated_replay_file_size() {
        auto label = std::make_unique<Label>(get_theme().body_font_desc.c_str(), "Estimated video max file size in RAM: 56.25MiB", get_color_theme().text_color);
        estimated_file_size_ptr = label.get();
        return label;
    }

    void SettingsPage::update_estimated_replay_file_size(std::string_view replay_storage_type) {
        const int64_t replay_time_seconds = sv_to_int<int64_t>(replay_time_entry_ptr->get_text());
        const int64_t video_bitrate_kbps = sv_to_int<int64_t>(video_bitrate_entry_ptr->get_text());
        const double video_filesize_mib = bytes_to_mebibytes((double)replay_time_seconds * (double)video_bitrate_kbps * 1000.0 / 8.0);

        char buffer[256];
        snprintf(buffer, sizeof(buffer), TR("Estimated video max file size %s: %s.\nChange video bitrate or replay duration to change file size."), replay_storage_type == "ram" ? TR("in RAM") : TR("on disk"), format_mebibytes(video_filesize_mib, 2).c_str());
        estimated_file_size_ptr->set_text(buffer);
    }

    void SettingsPage::update_replay_time_text() {
        int seconds = sv_to_int<int>(replay_time_entry_ptr->get_text());

        const int hours = seconds / 60 / 60;
        seconds -= (hours * 60 * 60);

        const int minutes = seconds / 60;
        seconds -= (minutes * 60);

        char buffer[256];
        snprintf(buffer, sizeof(buffer), "%02dh:%02dm:%02ds", hours, minutes, seconds);
        replay_time_label_ptr->set_text(buffer);
    }

    void SettingsPage::view_changed(bool advanced_view) {
        color_range_list_ptr->set_visible(advanced_view);
        color_compression_list_ptr->set_visible(advanced_view);
        audio_codec_ptr->set_visible(advanced_view);
        video_codec_ptr->set_visible(advanced_view);
        framerate_mode_list_ptr->set_visible(advanced_view);
        //vulkan_video_list_ptr->set_visible(advanced_view && supports_vulkan_video_encoding(gsr_info->supported_video_codecs));
        general_subsection_ptr->set_visible(advanced_view);
        vulkan_video_list_ptr->set_visible(false);
        set_application_audio_options_visible(audio_track_section_list_ptr, advanced_view, *gsr_info);
        settings_scrollable_page_ptr->reset_scroll();
    }

    RecordOptions& SettingsPage::get_current_record_options() {
        switch(type) {
            default:
                assert(false);
            case Type::REPLAY: return config.replay_config.record_options;
            case Type::RECORD: return config.record_config.record_options;
            case Type::STREAM: return config.streaming_config.record_options;
        }
    }

    std::unique_ptr<CheckBox> SettingsPage::create_led_indicator() {
        char label_str[256];
        label_str[0] = '\0';
        switch(type) {
            case Type::REPLAY:
                snprintf(label_str, sizeof(label_str), "%s", TR("Show replay status with scroll lock LED"));
                break;
            case Type::RECORD:
                snprintf(label_str, sizeof(label_str), "%s", TR("Show recording status with scroll lock LED"));
                break;
            case Type::STREAM:
                snprintf(label_str, sizeof(label_str), "%s", TR("Show streaming status with scroll lock LED"));
                break;
        }

        auto checkbox = std::make_unique<CheckBox>(get_theme().body_font_desc.c_str(), label_str);
        checkbox->set_checked(false);
        led_indicator_checkbox_ptr = checkbox.get();
        return checkbox;
    }

    std::unique_ptr<CheckBox> SettingsPage::create_notifications() {
        char label_str[256];
        label_str[0] = '\0';
        switch(type) {
            case Type::REPLAY:
                snprintf(label_str, sizeof(label_str), "%s", TR("Show replay notifications"));
                break;
            case Type::RECORD:
                snprintf(label_str, sizeof(label_str), "%s", TR("Show recording notifications"));
                break;
            case Type::STREAM:
                snprintf(label_str, sizeof(label_str), "%s", TR("Show streaming notifications"));
                break;
        }

        auto checkbox = std::make_unique<CheckBox>(get_theme().body_font_desc.c_str(), label_str);
        checkbox->set_checked(true);
        show_notification_checkbox_ptr = checkbox.get();
        return checkbox;
    }

    std::unique_ptr<List> SettingsPage::create_indicator() {
        auto list = std::make_unique<List>(List::Orientation::VERTICAL);
        list->add_widget(create_notifications());
        list->add_widget(create_led_indicator());
        return list;
    }

    std::unique_ptr<Widget> SettingsPage::create_low_power_mode() {
        auto list = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        list->set_visible(gsr_info->gpu_info.vendor == GpuVendor::AMD);

        auto checkbox = std::make_unique<CheckBox>(get_theme().body_font_desc.c_str(), TR("Record in low-power mode"));
        low_power_mode_checkbox_ptr = checkbox.get();

        list->add_widget(std::move(checkbox));

        auto info = std::make_unique<Image>(&get_theme().question_mark_texture, low_power_mode_checkbox_ptr->get_size(), Image::ScaleBehavior::SCALE);
        info->set_tooltip_text(
            TR("Do not force the GPU to go into high performance mode when recording.\n"
               "May affect recording performance, especially when playing a video at the same time.\n"
               "If enabled then it's recommended to use sync to content frame rate mode to reduce power usage when idle.")
        );
        Image *info_ptr = info.get();
        info->on_mouse_move = [info_ptr](bool inside) {
            if(inside)
                set_current_tooltip(info_ptr);
            else
                remove_as_current_tooltip(info_ptr);
        };
        list->add_widget(std::move(info));

        return list;
    }

    void SettingsPage::add_replay_widgets() {
        auto file_info_list = std::make_unique<List>(List::Orientation::VERTICAL);
        auto file_info_data_list = std::make_unique<List>(List::Orientation::HORIZONTAL);
        file_info_data_list->add_widget(create_save_directory(TR("Directory to save replays:")));
        file_info_data_list->add_widget(create_container_section());
        file_info_data_list->add_widget(create_replay_time());
        file_info_list->add_widget(std::move(file_info_data_list));
        file_info_list->add_widget(create_estimated_replay_file_size());
        settings_list_ptr->add_widget(std::make_unique<Subsection>(TR("File info"), std::move(file_info_list), mgl::vec2f(settings_scrollable_page_ptr->get_inner_size().x, 0.0f)));

        auto general_list = std::make_unique<List>(List::Orientation::VERTICAL);
        List *general_list_ptr = general_list.get();
        auto general_subsection = std::make_unique<Subsection>(TR("General"), std::move(general_list), mgl::vec2f(settings_scrollable_page_ptr->get_inner_size().x, 0.0f));
        general_subsection_ptr = general_subsection.get();

        general_list_ptr->add_widget(create_replay_storage());
        general_list_ptr->add_widget(std::make_unique<LineSeparator>(LineSeparator::Orientation::HORIZONTAL, general_subsection->get_inner_size().x));
        general_list_ptr->add_widget(create_organize_into_folders());
        general_list_ptr->add_widget(std::make_unique<LineSeparator>(LineSeparator::Orientation::HORIZONTAL, general_subsection->get_inner_size().x));
        general_list_ptr->add_widget(create_organize_into_filename());
        general_list_ptr->add_widget(std::make_unique<LineSeparator>(LineSeparator::Orientation::HORIZONTAL, general_subsection->get_inner_size().x));
        general_list_ptr->add_widget(create_restart_replay_on_save());
#ifdef _WIN32
        general_list_ptr->add_widget(create_ask_capture_source_on_start());
#endif
        general_list_ptr->add_widget(create_low_power_mode());
        general_list_ptr->add_widget(create_custom_script());

        settings_list_ptr->add_widget(std::move(general_subsection));
        settings_list_ptr->add_widget(std::make_unique<Subsection>(TR("Replay indicator"), create_indicator(), mgl::vec2f(settings_scrollable_page_ptr->get_inner_size().x, 0.0f)));
        settings_list_ptr->add_widget(std::make_unique<Subsection>(TR("Autostart"), create_start_replay_automatically_section(), mgl::vec2f(settings_scrollable_page_ptr->get_inner_size().x, 0.0f)));

        view_radio_button_ptr->on_selection_changed = [this](std::string_view, std::string_view id) {
            view_changed(id == "advanced");
            return true;
        };
        view_radio_button_ptr->on_selection_changed(TR("Simple"), "simple");

        replay_time_entry_ptr->on_changed = [this](std::string_view) {
            update_estimated_replay_file_size(replay_storage_button_ptr->get_selected_id());
            update_replay_time_text();
        };

        video_bitrate_entry_ptr->on_changed = [this](std::string_view) {
            update_estimated_replay_file_size(replay_storage_button_ptr->get_selected_id());
        };
    }

    std::unique_ptr<Widget> SettingsPage::create_organize_into_folders() {
        auto list = std::make_unique<List>(List::Orientation::VERTICAL);

        list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Organize videos into folders:"), get_color_theme().text_color));

        auto organize_folders_radio_button = std::make_unique<RadioButton>(get_theme().body_font_desc.c_str(), RadioButton::Orientation::HORIZONTAL);
        organize_folders_radio_button_ptr = organize_folders_radio_button.get();
        organize_folders_radio_button->add_item(TR("No"), "no");
        organize_folders_radio_button->add_item(TR("Yes"), "yes");
        organize_folders_radio_button->add_item(TR("Yes, but only for videos of games"), "yes_only_games");
        list->add_widget(std::move(organize_folders_radio_button));

        return list;
    }

    std::unique_ptr<Widget> SettingsPage::create_organize_into_filename() {
        auto list = std::make_unique<List>(List::Orientation::VERTICAL);

        list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Name the video file after the captured application:"), get_color_theme().text_color));

        auto organize_filename_radio_button = std::make_unique<RadioButton>(get_theme().body_font_desc.c_str(), RadioButton::Orientation::HORIZONTAL);
        organize_filename_radio_button_ptr = organize_filename_radio_button.get();
        organize_filename_radio_button->add_item(TR("No"), "no");
        organize_filename_radio_button->add_item(TR("Yes"), "yes");
        organize_filename_radio_button->add_item(TR("Yes, but only for videos of games"), "yes_only_games");
        list->add_widget(std::move(organize_filename_radio_button));

        return list;
    }

    std::unique_ptr<Widget> SettingsPage::create_custom_script() {
        auto list = std::make_unique<List>(List::Orientation::VERTICAL);
        list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Command to run on the saved video:"), get_color_theme().text_color));

        auto custom_script_entry = std::make_unique<Entry>(get_theme().body_font_desc.c_str(), "", (int)(2.0f*mgl::Text::get_font_size_from_font_description(get_theme().body_font_desc.c_str()) * 20));
        custom_script_entry_ptr = custom_script_entry.get();
        list->add_widget(std::move(custom_script_entry));

        return list;
    }

    std::unique_ptr<Label> SettingsPage::create_estimated_record_file_size() {
        auto label = std::make_unique<Label>(get_theme().body_font_desc.c_str(), "Estimated video file size per minute (excluding audio): 321.87MiB", get_color_theme().text_color);
        estimated_file_size_ptr = label.get();
        return label;
    }

    void SettingsPage::update_estimated_record_file_size() {
        const int64_t video_bytes_per_second = sv_to_int<int64_t>(video_bitrate_entry_ptr->get_text()) * 1000LL / 8LL;
        const double video_filesize_mib_per_minute = bytes_to_mebibytes(60.0 * (double)video_bytes_per_second);

        char buffer[512];
        snprintf(buffer, sizeof(buffer), TR("Estimated video file size per minute (excluding audio): %s"), format_mebibytes(video_filesize_mib_per_minute, 2).c_str());
        estimated_file_size_ptr->set_text(buffer);
    }

    void SettingsPage::add_record_widgets() {
        auto file_info_list = std::make_unique<List>(List::Orientation::VERTICAL);
        auto file_info_data_list = std::make_unique<List>(List::Orientation::HORIZONTAL);
        file_info_data_list->add_widget(create_save_directory(TR("Directory to save videos:")));
        file_info_data_list->add_widget(create_container_section());
        file_info_list->add_widget(std::move(file_info_data_list));
        file_info_list->add_widget(create_estimated_record_file_size());

        settings_list_ptr->add_widget(std::make_unique<Subsection>(TR("File info"), std::move(file_info_list), mgl::vec2f(settings_scrollable_page_ptr->get_inner_size().x, 0.0f)));

        auto general_list = std::make_unique<List>(List::Orientation::VERTICAL);
        List *general_list_ptr = general_list.get();
        auto general_subsection = std::make_unique<Subsection>(TR("General"), std::move(general_list), mgl::vec2f(settings_scrollable_page_ptr->get_inner_size().x, 0.0f));
        general_subsection_ptr = general_subsection.get();

        general_list_ptr->add_widget(create_organize_into_folders());
        general_list_ptr->add_widget(std::make_unique<LineSeparator>(LineSeparator::Orientation::HORIZONTAL, general_subsection->get_inner_size().x));
        general_list_ptr->add_widget(create_organize_into_filename());
        general_list_ptr->add_widget(std::make_unique<LineSeparator>(LineSeparator::Orientation::HORIZONTAL, general_subsection->get_inner_size().x));
        general_list_ptr->add_widget(create_low_power_mode());
        general_list_ptr->add_widget(create_custom_script());

        settings_list_ptr->add_widget(std::move(general_subsection));
        settings_list_ptr->add_widget(std::make_unique<Subsection>(TR("Recording indicator"), create_indicator(), mgl::vec2f(settings_scrollable_page_ptr->get_inner_size().x, 0.0f)));

        view_radio_button_ptr->on_selection_changed = [this](std::string_view, std::string_view id) {
            view_changed(id == "advanced");
            return true;
        };
        view_radio_button_ptr->on_selection_changed(TR("Simple"), "simple");

        video_bitrate_entry_ptr->on_changed = [this](std::string_view) {
            update_estimated_record_file_size();
        };
    }

    std::unique_ptr<ComboBox> SettingsPage::create_streaming_service_box() {
        auto streaming_service_box = std::make_unique<ComboBox>(get_theme().body_font_desc.c_str());
        streaming_service_box->add_item(TR("Twitch"), "twitch");
        streaming_service_box->add_item(TR("YouTube"), "youtube");
        streaming_service_box->add_item(TR("Rumble"), "rumble");
        streaming_service_box->add_item(TR("Kick"), "kick");
        if(gsr_info->supported_containers.whip) // Whip requires gpu screen recorder built with ffmpeg 8.0 or later
            streaming_service_box->add_item(TR("WHIP"), "whip");
        streaming_service_box->add_item(TR("Custom"), "custom");
        streaming_service_box_ptr = streaming_service_box.get();
        return streaming_service_box;
    }

    std::unique_ptr<List> SettingsPage::create_streaming_service_section() {
        auto streaming_service_list = std::make_unique<List>(List::Orientation::VERTICAL);
        streaming_service_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Stream service:"), get_color_theme().text_color));
        streaming_service_list->add_widget(create_streaming_service_box());
        return streaming_service_list;
    }

    static std::unique_ptr<Button> create_mask_toggle_button(Entry *entry_to_toggle, mgl::vec2f size) {
        auto button = std::make_unique<Button>(get_theme().body_font_desc.c_str(), "", size, mgl::Color(0, 0, 0, 0));
        Button *button_ptr = button.get();
        button->set_icon(&get_theme().masked_texture);
        button->on_click = [entry_to_toggle, button_ptr]() {
            const bool is_masked = entry_to_toggle->is_masked();
            button_ptr->set_icon(is_masked ? &get_theme().unmasked_texture : &get_theme().masked_texture);
            entry_to_toggle->set_masked(!is_masked);
        };
        return button;
    }

    static Entry* add_stream_key_entry_to_list(List *stream_key_list) {
        auto list = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        auto key_entry = std::make_unique<Entry>(get_theme().body_font_desc.c_str(), "", 2.0f*mgl::Text::get_font_size_from_font_description(get_theme().body_font_desc.c_str()) * 20);
        key_entry->set_masked(true);
        Entry *key_entry_ptr = key_entry.get();
        const float mask_icon_size = key_entry_ptr->get_size().y * 0.9f;
        list->add_widget(std::move(key_entry));
        list->add_widget(create_mask_toggle_button(key_entry_ptr, mgl::vec2f(mask_icon_size, mask_icon_size)));
        stream_key_list->add_widget(std::move(list));
        return key_entry_ptr;
    }

    std::unique_ptr<List> SettingsPage::create_stream_key_section() {
        auto stream_key_list = std::make_unique<List>(List::Orientation::VERTICAL);
        stream_key_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Stream key:"), get_color_theme().text_color));

        twitch_stream_key_entry_ptr = add_stream_key_entry_to_list(stream_key_list.get());
        youtube_stream_key_entry_ptr = add_stream_key_entry_to_list(stream_key_list.get());
        rumble_stream_key_entry_ptr = add_stream_key_entry_to_list(stream_key_list.get());

        stream_key_list_ptr = stream_key_list.get();
        return stream_key_list;
    }

    std::unique_ptr<List> SettingsPage::create_stream_kick_url() {
        auto list = std::make_unique<List>(List::Orientation::VERTICAL);
        auto stream_url_entry = std::make_unique<Entry>(get_theme().body_font_desc.c_str(), "", 2.0f*mgl::Text::get_font_size_from_font_description(get_theme().body_font_desc.c_str()) * 20);
        kick_stream_url_entry_ptr = stream_url_entry.get();
        list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Stream URL:"), get_color_theme().text_color));
        list->add_widget(std::move(stream_url_entry));
        return list;
    }

    std::unique_ptr<List> SettingsPage::create_stream_kick_key() {
        auto list = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        auto stream_key_entry = std::make_unique<Entry>(get_theme().body_font_desc.c_str(), "", 2.0f*mgl::Text::get_font_size_from_font_description(get_theme().body_font_desc.c_str()) * 20);
        stream_key_entry->set_masked(true);
        kick_stream_key_entry_ptr = stream_key_entry.get();
        const float mask_icon_size = kick_stream_key_entry_ptr->get_size().y * 1.0f;
        list->add_widget(std::move(stream_key_entry));
        list->add_widget(create_mask_toggle_button(kick_stream_key_entry_ptr, mgl::vec2f(mask_icon_size, mask_icon_size)));
        return list;
    }

    std::unique_ptr<List> SettingsPage::create_stream_kick_section() {
        auto kick_stream_list = std::make_unique<List>(List::Orientation::VERTICAL);

        auto stream_url_list = std::make_unique<List>(List::Orientation::HORIZONTAL);
        stream_url_list->add_widget(create_stream_kick_url());

        kick_stream_list->add_widget(std::move(stream_url_list));
        kick_stream_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Stream key:"), get_color_theme().text_color));
        kick_stream_list->add_widget(create_stream_kick_key());

        kick_stream_list_ptr = kick_stream_list.get();
        return kick_stream_list;
    }

    std::unique_ptr<List> SettingsPage::create_stream_whip_url() {
        auto list = std::make_unique<List>(List::Orientation::VERTICAL);
        auto stream_url_entry = std::make_unique<Entry>(get_theme().body_font_desc.c_str(), "", 2.0f*mgl::Text::get_font_size_from_font_description(get_theme().body_font_desc.c_str()) * 20);
        whip_stream_url_entry_ptr = stream_url_entry.get();
        list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Stream URL:"), get_color_theme().text_color));
        list->add_widget(std::move(stream_url_entry));
        return list;
    }

    std::unique_ptr<List> SettingsPage::create_stream_whip_bearer_token() {
        auto list = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        auto bearer_token_entry = std::make_unique<Entry>(get_theme().body_font_desc.c_str(), "", 2.0f*mgl::Text::get_font_size_from_font_description(get_theme().body_font_desc.c_str()) * 20);
        bearer_token_entry->set_masked(true);
        whip_stream_bearer_token_entry_ptr = bearer_token_entry.get();
        const float mask_icon_size = whip_stream_bearer_token_entry_ptr->get_size().y * 1.0f;
        list->add_widget(std::move(bearer_token_entry));
        list->add_widget(create_mask_toggle_button(whip_stream_bearer_token_entry_ptr, mgl::vec2f(mask_icon_size, mask_icon_size)));
        return list;
    }

    std::unique_ptr<List> SettingsPage::create_stream_whip_section() {
        auto whip_stream_list = std::make_unique<List>(List::Orientation::VERTICAL);

        auto stream_url_list = std::make_unique<List>(List::Orientation::HORIZONTAL);
        stream_url_list->add_widget(create_stream_whip_url());

        whip_stream_list->add_widget(std::move(stream_url_list));
        whip_stream_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Bearer token (optional):"), get_color_theme().text_color));
        whip_stream_list->add_widget(create_stream_whip_bearer_token());

        whip_stream_list_ptr = whip_stream_list.get();
        return whip_stream_list;
    }

    std::unique_ptr<List> SettingsPage::create_stream_custom_url() {
        auto list = std::make_unique<List>(List::Orientation::VERTICAL);
        auto stream_url_entry = std::make_unique<Entry>(get_theme().body_font_desc.c_str(), "", 2.0f*mgl::Text::get_font_size_from_font_description(get_theme().body_font_desc.c_str()) * 20);
        stream_url_entry_ptr = stream_url_entry.get();
        list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Stream URL:"), get_color_theme().text_color));
        list->add_widget(std::move(stream_url_entry));
        return list;
    }

    std::unique_ptr<List> SettingsPage::create_stream_custom_key() {
        auto list = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        auto stream_key_entry = std::make_unique<Entry>(get_theme().body_font_desc.c_str(), "", 2.0f*mgl::Text::get_font_size_from_font_description(get_theme().body_font_desc.c_str()) * 20);
        stream_key_entry->set_masked(true);
        stream_key_entry_ptr = stream_key_entry.get();
        const float mask_icon_size = stream_key_entry_ptr->get_size().y * 0.9f;
        list->add_widget(std::move(stream_key_entry));
        list->add_widget(create_mask_toggle_button(stream_key_entry_ptr, mgl::vec2f(mask_icon_size, mask_icon_size)));
        return list;
    }

    std::unique_ptr<List> SettingsPage::create_stream_custom_section() {
        auto custom_stream_list = std::make_unique<List>(List::Orientation::VERTICAL);

        auto stream_url_list = std::make_unique<List>(List::Orientation::HORIZONTAL);
        stream_url_list->add_widget(create_stream_custom_url());
        stream_url_list->add_widget(create_stream_container());

        custom_stream_list->add_widget(std::move(stream_url_list));
        custom_stream_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Stream key:"), get_color_theme().text_color));
        custom_stream_list->add_widget(create_stream_custom_key());

        custom_stream_list_ptr = custom_stream_list.get();
        return custom_stream_list;
    }

    std::unique_ptr<ComboBox> SettingsPage::create_stream_container_box() {
        auto container_box = std::make_unique<ComboBox>(get_theme().body_font_desc.c_str());
        container_box->add_item("mp4", "mp4");
        container_box->add_item("flv", "flv");
        container_box->add_item("ts", "mpegts");
        container_box->add_item("m3u8", "hls");
        container_box_ptr = container_box.get();
        return container_box;
    }
    
    std::unique_ptr<List> SettingsPage::create_stream_container() {
        auto container_list = std::make_unique<List>(List::Orientation::VERTICAL);
        container_list->add_widget(std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("Container:"), get_color_theme().text_color));
        container_list->add_widget(create_stream_container_box());
        return container_list;
    }

    void SettingsPage::add_stream_widgets() {
        auto streaming_info_list = std::make_unique<List>(List::Orientation::HORIZONTAL);
        streaming_info_list->add_widget(create_streaming_service_section());
        streaming_info_list->add_widget(create_stream_key_section());
        streaming_info_list->add_widget(create_stream_kick_section());
        streaming_info_list->add_widget(create_stream_whip_section());
        streaming_info_list->add_widget(create_stream_custom_section());

        settings_list_ptr->add_widget(std::make_unique<Subsection>(TR("Streaming info"), std::move(streaming_info_list), mgl::vec2f(settings_scrollable_page_ptr->get_inner_size().x, 0.0f)));

        auto general_list = std::make_unique<List>(List::Orientation::VERTICAL);
        general_list->add_widget(create_low_power_mode());

        auto general_subsection = std::make_unique<Subsection>(TR("General"), std::move(general_list), mgl::vec2f(settings_scrollable_page_ptr->get_inner_size().x, 0.0f));
        general_subsection_ptr = general_subsection.get();
        settings_list_ptr->add_widget(std::move(general_subsection));
        settings_list_ptr->add_widget(std::make_unique<Subsection>(TR("Streaming indicator"), create_indicator(), mgl::vec2f(settings_scrollable_page_ptr->get_inner_size().x, 0.0f)));

        streaming_service_box_ptr->on_selection_changed = [this](std::string_view, std::string_view id) {
            const bool twitch_option = id == "twitch";
            const bool youtube_option = id == "youtube";
            const bool rumble_option = id == "rumble";
            const bool kick_option = id == "kick";
            const bool whip_option = id == "whip";
            const bool custom_option = id == "custom";
            stream_key_list_ptr->set_visible(!custom_option && !kick_option && !whip_option);
            custom_stream_list_ptr->set_visible(custom_option);
            kick_stream_list_ptr->set_visible(kick_option);
            whip_stream_list_ptr->set_visible(whip_option);
            twitch_stream_key_entry_ptr->get_parent_widget()->set_visible(twitch_option);
            youtube_stream_key_entry_ptr->get_parent_widget()->set_visible(youtube_option);
            rumble_stream_key_entry_ptr->get_parent_widget()->set_visible(rumble_option);
            return true;
        };
        streaming_service_box_ptr->on_selection_changed("Twitch", "twitch");

        view_radio_button_ptr->on_selection_changed = [this](std::string_view, std::string_view id) {
            view_changed(id == "advanced");
            return true;
        };
        view_radio_button_ptr->on_selection_changed(TR("Simple"), "simple");
    }

    void SettingsPage::on_volume_slider_changed(int category, int value) {
        if(category == 0)
            live_mic_volume = value;
        else if(category == 1)
            live_system_volume = value;
        else
            live_app_volume = value;

        if(on_live_volumes_changed)
            on_live_volumes_changed(live_mic_volume, live_system_volume, live_app_volume);
    }

    void SettingsPage::on_navigate_away_from_page() {
        save();
    }

    void SettingsPage::load() {
        switch(type) {
            case Type::REPLAY:
                load_replay();
                break;
            case Type::RECORD:
                load_record();
                break;
            case Type::STREAM:
                load_stream();
                break;
        }
    }

    void SettingsPage::save() {
        Config prev_config = config;
        switch(type) {
            case Type::REPLAY:
                save_replay();
                break;
            case Type::RECORD:
                save_record();
                break;
            case Type::STREAM:
                save_stream();
                break;
        }
        save_config(config);

        if(on_config_changed && config != prev_config)
            on_config_changed();
    }

    static const std::string* get_application_audio_by_name_case_insensitive(const std::vector<std::string> &application_audio, const std::string &name) {
        for(const auto &app_audio : application_audio) {
            if(strcasecmp(app_audio.c_str(), name.c_str()) == 0)
                return &app_audio;
        }
        return nullptr;
    }

    void SettingsPage::load_audio_tracks(const RecordOptions &record_options) {
        audio_track_section_list_ptr->clear();
        for(const AudioTrack &audio_track : record_options.audio_tracks_list) {
            auto audio_track_section = create_audio_track_section(audio_section_ptr);
            List *audio_track_section_items_list_ptr = dynamic_cast<List*>(audio_track_section->get_inner_widget());
            List *audio_input_list_ptr = dynamic_cast<List*>(audio_track_section_items_list_ptr->get_child_widget_by_index(2));
            CheckBox *application_audio_invert_checkbox_ptr = dynamic_cast<CheckBox*>(audio_track_section_items_list_ptr->get_child_widget_by_index(3));
            List *custom_audio_track_name_list_ptr = dynamic_cast<List*>(audio_track_section_items_list_ptr->get_child_widget_by_index(5));
            application_audio_invert_checkbox_ptr->set_checked(audio_track.application_audio_invert);
            dynamic_cast<Entry*>(custom_audio_track_name_list_ptr->get_child_widget_by_index(1))->set_text(audio_track.name);
            audio_input_list_ptr->clear();
            for(const std::string &audio_input_raw : audio_track.audio_inputs) {
                int vol = 100;
                // Strip |vol=NN for id matching, keep vol for the row widget.
                const std::string audio_input_base = souris_split_vol_suffix(audio_input_raw, vol);
                auto set_row_vol = [&](List *row) {
                    souris_slider_set_vol(row, vol);
                };
                if(starts_with(audio_input_base, "app:")) {
                    // No silent drop: still show the row even without PipeWire
                    // support so the user sees what would be recorded.
                    std::string audio_track_name = audio_input_base.substr(4);
                    // vol suffix may trail the app name (app:firefox|vol=80 was
                    // already split, but be defensive).
                    int inner_vol = 100;
                    const std::string app_base = souris_split_vol_suffix(audio_track_name, inner_vol);
                    if(inner_vol != 100) vol = inner_vol;
                    audio_track_name = app_base;
                    const std::string *app_audio = get_application_audio_by_name_case_insensitive(application_audio, audio_track_name);
                    if(app_audio) {
                        std::unique_ptr<List> application_audio_widget = create_application_audio(audio_input_list_ptr);
                        ComboBox *application_audio_box = find_combobox_in_widget(application_audio_widget.get());
                        if(application_audio_box)
                            application_audio_box->set_selected_item(*app_audio);
                        set_row_vol(application_audio_widget.get());
                        audio_input_list_ptr->add_widget(std::move(application_audio_widget));
                    } else {
                        std::unique_ptr<List> application_audio_widget = create_custom_application_audio(audio_input_list_ptr);
                        Entry *application_audio_entry = find_entry_in_widget(application_audio_widget.get());
                        if(application_audio_entry)
                            application_audio_entry->set_text(std::move(audio_track_name));
                        set_row_vol(application_audio_widget.get());
                        audio_input_list_ptr->add_widget(std::move(application_audio_widget));
                    }
                } else if(starts_with(audio_input_base, "device:")) {
                    int dev_vol = vol;
                    std::string device_name = audio_input_base.substr(7);
                    // device:xxx|vol= was split above; handle nested just in case.
                    device_name = souris_split_vol_suffix(device_name, dev_vol);
                    if(dev_vol != 100) vol = dev_vol;
                    const AudioDeviceType audio_device_type = audio_device_is_output(device_name) ? AudioDeviceType::OUTPUT : AudioDeviceType::INPUT;
                    std::unique_ptr<List> audio_track_widget = create_audio_device(audio_device_type, audio_input_list_ptr);
                    ComboBox *audio_device_box = find_combobox_in_widget(audio_track_widget.get());
                    if(audio_device_box)
                        audio_device_box->set_selected_item(device_name);
                    if(Slider *audio_device_slider = find_slider_in_widget(audio_track_widget.get())) {
                        audio_device_slider->set_meter_device_id(audio_device_box
                            ? std::string(audio_device_box->get_selected_id()) : device_name);
                    }
                    set_row_vol(audio_track_widget.get());
                    audio_input_list_ptr->add_widget(std::move(audio_track_widget));
                } else {
                    int bare_vol = vol;
                    std::string bare = souris_split_vol_suffix(audio_input_base, bare_vol);
                    if(bare_vol != 100) vol = bare_vol;
                    const AudioDeviceType audio_device_type = audio_device_is_output(bare) ? AudioDeviceType::OUTPUT : AudioDeviceType::INPUT;
                    std::unique_ptr<List> audio_track_widget = create_audio_device(audio_device_type, audio_input_list_ptr);
                    ComboBox *audio_device_box = find_combobox_in_widget(audio_track_widget.get());
                    if(audio_device_box)
                        audio_device_box->set_selected_item(bare);
                    if(Slider *audio_device_slider = find_slider_in_widget(audio_track_widget.get())) {
                        audio_device_slider->set_meter_device_id(audio_device_box
                            ? std::string(audio_device_box->get_selected_id()) : bare);
                    }
                    set_row_vol(audio_track_widget.get());
                    audio_input_list_ptr->add_widget(std::move(audio_track_widget));
                }
            }

            audio_track_section_list_ptr->add_widget(std::move(audio_track_section));

            if(type == Type::STREAM)
                break;
        }

        if(type == Type::STREAM && audio_track_section_list_ptr->get_num_children() == 0) {
            auto audio_track_section = create_audio_track_section(audio_section_ptr);
            audio_track_section_list_ptr->add_widget(std::move(audio_track_section));
        }

        update_application_audio_warning_visibility();
    }

    void SettingsPage::load_common(RecordOptions &record_options) {
        std::string record_area_option = record_options.record_area_option;
#ifdef _WIN32
        if(record_area_option == "screen" && !capture_options.monitors.empty())
            record_area_option = capture_options.monitors.front().name;
#endif
        record_area_box_ptr->set_selected_item(record_area_option);
        change_video_resolution_checkbox_ptr->set_checked(record_options.change_video_resolution);
        load_audio_tracks(record_options);
        // Deprecated global volumes: still read from old configs for
        // migration, but no longer shown or emitted. Per-track vol= rules.
        if(record_options.mic_volume != 100 || record_options.system_volume != 100 || record_options.app_volume != 100) {
            fprintf(stderr, "Warning: global mic/system/app volumes are deprecated and ignored; set a 0-100 volume on each audio input instead\n");
        }
        color_range_box_ptr->set_selected_item(record_options.color_range);
        color_compression_box_ptr->set_selected_item(record_options.pixel_format);
        video_quality_box_ptr->set_selected_item(record_options.video_quality);
        video_codec_box_ptr->set_selected_item(record_options.video_codec);
        audio_codec_box_ptr->set_selected_item(record_options.audio_codec);
        framerate_mode_box_ptr->set_selected_item(record_options.framerate_mode);
        view_radio_button_ptr->set_selected_item(record_options.advanced_view ? "advanced" : "simple");
        // TODO:
        //record_options.overclock = false;
        if(record_cursor_checkbox_ptr)
            record_cursor_checkbox_ptr->set_checked(record_options.record_cursor);
        show_notification_checkbox_ptr->set_checked(record_options.show_notifications);
        led_indicator_checkbox_ptr->set_checked(record_options.use_led_indicator);
        low_power_mode_checkbox_ptr->set_checked(record_options.low_power_mode);
        enable_vulkan_checkbox_ptr->set_checked(record_options.enable_vulkan_video_encoding);

        char webcam_setup_str[256];
        snprintf(webcam_setup_str, sizeof(webcam_setup_str), "%dx%d@%dhz", record_options.webcam_camera_width, record_options.webcam_camera_height, record_options.webcam_camera_fps);

        webcam_sources_box_ptr->set_selected_item(record_options.webcam_source);
        flip_camera_horizontally_checkbox_ptr->set_checked(record_options.webcam_flip_horizontally);
        webcam_video_format_box_ptr->set_selected_item(record_options.webcam_video_format);
        webcam_video_setup_box_ptr->set_selected_item(webcam_setup_str);
        webcam_box_pos.x = ((float)record_options.webcam_x / 100.0f) * screen_inner_size.x;
        webcam_box_pos.y = ((float)record_options.webcam_y / 100.0f) * screen_inner_size.y;
        webcam_box_size.x = ((float)record_options.webcam_width / 100.0f * screen_inner_size.x);
        webcam_box_size.y = ((float)record_options.webcam_height / 100.0f * screen_inner_size.y);

        if(selected_camera_setup.has_value())
            webcam_box_size = clamp_keep_aspect_ratio(selected_camera_setup->resolution.to_vec2f(), webcam_box_size);

        if(record_options.record_area_width == 0)
            record_options.record_area_width = 1920;

        if(record_options.record_area_height == 0)
            record_options.record_area_height = 1080;

        if(record_options.video_width == 0)
            record_options.video_width = 1920;

        if(record_options.video_height == 0)
            record_options.video_height = 1080;

        if(record_options.record_area_width < 32)
            record_options.record_area_width = 32;
        area_width_entry_ptr->set_text(std::to_string(record_options.record_area_width));

        if(record_options.record_area_height < 32)
            record_options.record_area_height = 32;
        area_height_entry_ptr->set_text(std::to_string(record_options.record_area_height));

        if(record_options.video_width < 32)
            record_options.video_width = 32;
        video_width_entry_ptr->set_text(std::to_string(record_options.video_width));

        if(record_options.video_height < 32)
            record_options.video_height = 32;
        video_height_entry_ptr->set_text(std::to_string(record_options.video_height));

        if(record_options.fps < 1)
            record_options.fps = 1;
        framerate_entry_ptr->set_text(std::to_string(record_options.fps));

        if(record_options.video_bitrate < 1)
            record_options.video_bitrate = 1;
        video_bitrate_entry_ptr->set_text(std::to_string(record_options.video_bitrate));

        if(scaler_mode_box_ptr)
            scaler_mode_box_ptr->set_selected_item(record_options.scaler_mode.empty() ? "lanczos" : record_options.scaler_mode);
        if(cas_sharpness_slider_ptr)
            cas_sharpness_slider_ptr->set_value(record_options.cas_sharpness);
        if(audio_limiter_checkbox_ptr)
            audio_limiter_checkbox_ptr->set_checked(record_options.audio_limiter_enabled);
        if(mic_noise_suppression_checkbox_ptr)
            mic_noise_suppression_checkbox_ptr->set_checked(record_options.mic_noise_suppression_enabled);
        if(remember_portal_window_checkbox_ptr)
            remember_portal_window_checkbox_ptr->set_checked(record_options.remember_portal_window);
        if(video_resolution_preset_box_ptr) {
            const int w = record_options.video_width;
            const int h = record_options.video_height;
            if(!record_options.change_video_resolution) {
                video_resolution_preset_box_ptr->set_selected_item("native", false);
            } else if(w == 3840 && h == 2160) {
                video_resolution_preset_box_ptr->set_selected_item("3840x2160", false);
            } else if(w == 2560 && h == 1440) {
                video_resolution_preset_box_ptr->set_selected_item("2560x1440", false);
            } else if(w == 1920 && h == 1080) {
                video_resolution_preset_box_ptr->set_selected_item("1920x1080", false);
            } else if(w == 1600 && h == 900) {
                video_resolution_preset_box_ptr->set_selected_item("1600x900", false);
            } else if(w == 1280 && h == 720) {
                video_resolution_preset_box_ptr->set_selected_item("1280x720", false);
            } else {
                video_resolution_preset_box_ptr->set_selected_item("custom", false);
            }
        }
    }

    void SettingsPage::load_replay() {
        load_common(config.replay_config.record_options);
        replay_storage_button_ptr->set_selected_item(config.replay_config.replay_storage);
        turn_on_replay_automatically_mode_ptr->set_selected_item(config.replay_config.turn_on_replay_automatically_mode);
        organize_folders_radio_button_ptr->set_selected_item(config.replay_config.organize_into_folders);
        organize_filename_radio_button_ptr->set_selected_item(config.replay_config.name_after_captured_application);
        custom_script_entry_ptr->set_text(config.replay_config.custom_script);
        replay_power_supply_checkbox_ptr->set_checked(config.replay_config.only_start_replay_if_power_supply_connected);
        if(restart_replay_on_save)
            restart_replay_on_save->set_checked(config.replay_config.restart_replay_on_save);
        if(ask_capture_source_on_start_ptr)
            ask_capture_source_on_start_ptr->set_checked(config.replay_config.ask_capture_source_on_start);
        
        save_directory_button_ptr->set_text(config.replay_config.save_directory);
        container_box_ptr->set_selected_item(config.replay_config.container);

        if(config.replay_config.replay_time < 2)
            config.replay_config.replay_time = 2;
        if(config.replay_config.replay_time > 86400)
            config.replay_config.replay_time = 86400;
        replay_time_entry_ptr->set_text(std::to_string(config.replay_config.replay_time));
        if(replay_time_preset_box_ptr) {
            const int sec = config.replay_config.replay_time;
            if(sec == 15 || sec == 30 || sec == 45 || sec == 60 || sec == 120 || sec == 180 || sec == 300 || sec == 600 || sec == 900 || sec == 1200) {
                replay_time_preset_box_ptr->set_selected_item(std::to_string(sec), false);
            } else {
                replay_time_preset_box_ptr->set_selected_item("custom", false);
            }
        }
        update_replay_time_text();
    }

    void SettingsPage::load_record() {
        load_common(config.record_config.record_options);
        organize_folders_radio_button_ptr->set_selected_item(config.record_config.organize_into_folders);
        organize_filename_radio_button_ptr->set_selected_item(config.record_config.name_after_captured_application);
        custom_script_entry_ptr->set_text(config.record_config.custom_script);
        save_directory_button_ptr->set_text(config.record_config.save_directory);
        container_box_ptr->set_selected_item(config.record_config.container);
    }

    void SettingsPage::load_stream() {
        load_common(config.streaming_config.record_options);
        if(config.streaming_config.streaming_service == "whip" && !gsr_info->supported_containers.whip)
            config.streaming_config.streaming_service = "twitch";
        streaming_service_box_ptr->set_selected_item(config.streaming_config.streaming_service);
        youtube_stream_key_entry_ptr->set_text(config.streaming_config.youtube.stream_key);
        twitch_stream_key_entry_ptr->set_text(config.streaming_config.twitch.stream_key);
        rumble_stream_key_entry_ptr->set_text(config.streaming_config.rumble.stream_key);
        kick_stream_url_entry_ptr->set_text(config.streaming_config.kick.stream_url);
        kick_stream_key_entry_ptr->set_text(config.streaming_config.kick.stream_key);
        whip_stream_url_entry_ptr->set_text(config.streaming_config.whip.url);
        whip_stream_bearer_token_entry_ptr->set_text(config.streaming_config.whip.bearer_token);
        stream_url_entry_ptr->set_text(config.streaming_config.custom.url);
        stream_key_entry_ptr->set_text(config.streaming_config.custom.key);
        container_box_ptr->set_selected_item(config.streaming_config.custom.container);
    }

    static void save_audio_tracks(std::vector<AudioTrack> &audio_tracks, List *audio_track_section_list_ptr) {
        audio_tracks.clear();
        audio_track_section_list_ptr->for_each_child_widget([&audio_tracks](std::unique_ptr<Widget> &child_widget) {
            Subsection *audio_subsection = dynamic_cast<Subsection*>(child_widget.get());
            List *audio_track_section_items_list_ptr = dynamic_cast<List*>(audio_subsection->get_inner_widget());
            List *audio_input_list_ptr = dynamic_cast<List*>(audio_track_section_items_list_ptr->get_child_widget_by_index(2));
            CheckBox *application_audio_invert_checkbox_ptr = dynamic_cast<CheckBox*>(audio_track_section_items_list_ptr->get_child_widget_by_index(3));
            List *custom_audio_track_name_list_ptr = dynamic_cast<List*>(audio_track_section_items_list_ptr->get_child_widget_by_index(5));
            Entry *custom_audio_track_name_field = dynamic_cast<Entry*>(custom_audio_track_name_list_ptr->get_child_widget_by_index(1));
            audio_tracks.push_back({std::string(custom_audio_track_name_field->get_text()), std::vector<std::string>{}, application_audio_invert_checkbox_ptr->is_checked()});
            audio_input_list_ptr->for_each_child_widget([&audio_tracks](std::unique_ptr<Widget> &child_widget){
                List *audio_track_line = dynamic_cast<List*>(child_widget.get());
                const AudioTrackType audio_track_type = (AudioTrackType)(uintptr_t)audio_track_line->userdata;
                Slider *slider = find_slider_in_widget(audio_track_line);
                const int vol = slider ? slider->get_value() : 100;

                switch(audio_track_type) {
                    case AudioTrackType::DEVICE: {
                        ComboBox *audio_device_box = find_combobox_in_widget(audio_track_line);
                        if(audio_device_box)
                            audio_tracks.back().audio_inputs.push_back(souris_with_vol_suffix("device:" + std::string(audio_device_box->get_selected_id()), vol));
                        break;
                    }
                    case AudioTrackType::APPLICATION: {
                        ComboBox *application_audio_box = find_combobox_in_widget(audio_track_line);
                        if(application_audio_box)
                            audio_tracks.back().audio_inputs.push_back(souris_with_vol_suffix("app:" + std::string(application_audio_box->get_selected_id()), vol));
                        break;
                    }
                    case AudioTrackType::APPLICATION_CUSTOM: {
                        Entry *application_audio_entry = find_entry_in_widget(audio_track_line);
                        if(application_audio_entry)
                            audio_tracks.back().audio_inputs.push_back(souris_with_vol_suffix("app:" + std::string(application_audio_entry->get_text()), vol));
                        break;
                    }
                }
                return true;
            });

            return true;
        });
    }

    void SettingsPage::save_common(RecordOptions &record_options) {
        std::stoi("23");
        record_options.record_area_option = record_area_box_ptr->get_selected_id();
        record_options.record_area_width = sv_to_int<int32_t>(area_width_entry_ptr->get_text());
        record_options.record_area_height = sv_to_int<int32_t>(area_height_entry_ptr->get_text());
        record_options.video_width = sv_to_int<int32_t>(video_width_entry_ptr->get_text());
        record_options.video_height = sv_to_int<int32_t>(video_height_entry_ptr->get_text());
        record_options.fps = sv_to_int<int32_t>(framerate_entry_ptr->get_text());
        record_options.video_bitrate = sv_to_int<int32_t>(video_bitrate_entry_ptr->get_text());
        const std::string_view selected_res_preset = video_resolution_preset_box_ptr ? video_resolution_preset_box_ptr->get_selected_id() : "native";
        // The checkbox is authoritative. The preset only mirrors it. This
        // fixes the old bug where typing a custom resolution with the preset
        // on "Nativa" saved change_video_resolution=false and dropped -s.
        record_options.change_video_resolution = resolve_change_video_resolution(
            change_video_resolution_checkbox_ptr ? change_video_resolution_checkbox_ptr->is_checked() : false,
            change_video_resolution_checkbox_ptr != nullptr,
            std::string(selected_res_preset));
        save_audio_tracks(record_options.audio_tracks_list, audio_track_section_list_ptr);
        // Deprecated: overlay no longer edits global volumes. Force 100 so
        // stale non-100 values from old configs are never emitted.
        record_options.mic_volume = 100;
        record_options.system_volume = 100;
        record_options.app_volume = 100;
        record_options.color_range = color_range_box_ptr->get_selected_id();
        record_options.pixel_format = color_compression_box_ptr->get_selected_id();
        record_options.video_quality = video_quality_box_ptr->get_selected_id();
        record_options.video_codec = video_codec_box_ptr->get_selected_id();
        record_options.audio_codec = audio_codec_box_ptr->get_selected_id();
        record_options.framerate_mode = framerate_mode_box_ptr->get_selected_id();
        record_options.advanced_view = view_radio_button_ptr->get_selected_id() == "advanced";
        // TODO:
        //record_options.overclock = false;
        if(record_cursor_checkbox_ptr)
            record_options.record_cursor = record_cursor_checkbox_ptr->is_checked();
        if(show_notification_checkbox_ptr)
            record_options.show_notifications = show_notification_checkbox_ptr->is_checked();
        if(led_indicator_checkbox_ptr)
            record_options.use_led_indicator = led_indicator_checkbox_ptr->is_checked();
        if(low_power_mode_checkbox_ptr)
            record_options.low_power_mode = low_power_mode_checkbox_ptr->is_checked();
        if(enable_vulkan_checkbox_ptr)
            record_options.enable_vulkan_video_encoding = enable_vulkan_checkbox_ptr->is_checked();

        if(scaler_mode_box_ptr)
            record_options.scaler_mode = scaler_mode_box_ptr->get_selected_id();
        if(cas_sharpness_slider_ptr)
            record_options.cas_sharpness = cas_sharpness_slider_ptr->get_value();
        if(audio_limiter_checkbox_ptr)
            record_options.audio_limiter_enabled = audio_limiter_checkbox_ptr->is_checked();
        if(mic_noise_suppression_checkbox_ptr)
            record_options.mic_noise_suppression_enabled = mic_noise_suppression_checkbox_ptr->is_checked();
        if(remember_portal_window_checkbox_ptr)
            record_options.remember_portal_window = remember_portal_window_checkbox_ptr->is_checked();

        // TODO: Set selected_camera_setup properly when updating and shit

        if(selected_camera_setup.has_value())
            webcam_box_size = clamp_keep_aspect_ratio(selected_camera_setup->resolution.to_vec2f(), webcam_box_size);

        record_options.webcam_source = webcam_sources_box_ptr->get_selected_id();
        record_options.webcam_flip_horizontally = flip_camera_horizontally_checkbox_ptr->is_checked();
        record_options.webcam_x = std::round((webcam_box_pos.x / screen_inner_size.x) * 100.0f);
        record_options.webcam_y = std::round((webcam_box_pos.y / screen_inner_size.y) * 100.0f);
        record_options.webcam_width = std::round((webcam_box_size.x / screen_inner_size.x) * 100.0f);
        record_options.webcam_height = std::round((webcam_box_size.y / screen_inner_size.y) * 100.0f);

        if(record_options.record_area_width == 0)
            record_options.record_area_width = 1920;

        if(record_options.record_area_height == 0)
            record_options.record_area_height = 1080;

        if(record_options.video_width == 0)
            record_options.video_width = 1920;

        if(record_options.video_height == 0)
            record_options.video_height = 1080;

        if(record_options.record_area_width < 32) {
            record_options.record_area_width = 32;
            area_width_entry_ptr->set_text("32");
        }

        if(record_options.record_area_height < 32) {
            record_options.record_area_height = 32;
            area_height_entry_ptr->set_text("32");
        }

        if(record_options.video_width < 32) {
            record_options.video_width = 32;
            video_width_entry_ptr->set_text("32");
        }

        if(record_options.video_height < 32) {
            record_options.video_height = 32;
            video_height_entry_ptr->set_text("32");
        }

        if(record_options.fps < 1) {
            record_options.fps = 1;
            framerate_entry_ptr->set_text("1");
        }

        if(record_options.video_bitrate < 1) {
            record_options.video_bitrate = 1;
            video_bitrate_entry_ptr->set_text("1");
        }
    }

    void SettingsPage::save_replay() {
        save_common(config.replay_config.record_options);
        config.replay_config.turn_on_replay_automatically_mode = turn_on_replay_automatically_mode_ptr->get_selected_id();
        config.replay_config.organize_into_folders = organize_folders_radio_button_ptr->get_selected_id();
        config.replay_config.name_after_captured_application = organize_filename_radio_button_ptr->get_selected_id();
        config.replay_config.custom_script = custom_script_entry_ptr->get_text();
        config.replay_config.only_start_replay_if_power_supply_connected = replay_power_supply_checkbox_ptr->is_checked();
        if(restart_replay_on_save)
            config.replay_config.restart_replay_on_save = restart_replay_on_save->is_checked();
        if(ask_capture_source_on_start_ptr)
            config.replay_config.ask_capture_source_on_start = ask_capture_source_on_start_ptr->is_checked();
        config.replay_config.save_directory = save_directory_button_ptr->get_text();
        config.replay_config.container = container_box_ptr->get_selected_id();
        config.replay_config.replay_time = sv_to_int<int32_t>(replay_time_entry_ptr->get_text());
        config.replay_config.replay_storage = replay_storage_button_ptr->get_selected_id();

        if(config.replay_config.replay_time < 5) {
            config.replay_config.replay_time = 5;
            replay_time_entry_ptr->set_text("5");
        }
    }

    void SettingsPage::save_record() {
        save_common(config.record_config.record_options);
        config.record_config.organize_into_folders = organize_folders_radio_button_ptr->get_selected_id();
        config.record_config.name_after_captured_application = organize_filename_radio_button_ptr->get_selected_id();
        config.record_config.custom_script = custom_script_entry_ptr->get_text();
        config.record_config.save_directory = save_directory_button_ptr->get_text();
        config.record_config.container = container_box_ptr->get_selected_id();
    }

    void SettingsPage::save_stream() {
        save_common(config.streaming_config.record_options);
        config.streaming_config.streaming_service = streaming_service_box_ptr->get_selected_id();
        config.streaming_config.youtube.stream_key = youtube_stream_key_entry_ptr->get_text();
        config.streaming_config.twitch.stream_key = twitch_stream_key_entry_ptr->get_text();
        config.streaming_config.rumble.stream_key = rumble_stream_key_entry_ptr->get_text();
        config.streaming_config.kick.stream_url = kick_stream_url_entry_ptr->get_text();
        config.streaming_config.kick.stream_key = kick_stream_key_entry_ptr->get_text();
        config.streaming_config.whip.url = whip_stream_url_entry_ptr->get_text();
        config.streaming_config.whip.bearer_token = whip_stream_bearer_token_entry_ptr->get_text();
        config.streaming_config.custom.url = stream_url_entry_ptr->get_text();
        config.streaming_config.custom.key = stream_key_entry_ptr->get_text();
        config.streaming_config.custom.container = container_box_ptr->get_selected_id();
    }
}