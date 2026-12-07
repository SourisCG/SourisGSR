#include "../../include/gui/DirectoryButton.hpp"
#include "../../include/gui/FileChooser.hpp"
#include "../../include/gui/GsrPage.hpp"
#include "../../include/gui/PageStack.hpp"
#include "../../include/Theme.hpp"
#include "../../include/Translation.hpp"
#include "../../include/Utils.hpp"

#include <filesystem>
#include <string>

namespace gsr {
    static bool is_virtual_directory(const std::string &directory) {
        return directory == "Drives" || directory == "This PC" || directory == "PC";
    }

    static bool directory_exists(const std::string &directory) {
        if(directory.empty() || is_virtual_directory(directory))
            return false;

        std::error_code ec;
        return std::filesystem::is_directory(std::filesystem::u8path(directory), ec);
    }

    static std::string get_existing_fallback_directory() {
        std::string directory = get_videos_dir();
        if(directory_exists(directory))
            return directory;

        directory = get_home_dir();
        if(directory_exists(directory))
            return directory;

        return std::string();
    }

    static void open_directory_chooser(PageStack *page_stack, Button *directory_button, const std::string &page_name) {
        auto select_directory_page = std::make_unique<GsrPage>(TR("File"), page_name.c_str());
        select_directory_page->add_button(TR("Save"), "save", get_color_theme().tint_color);
        select_directory_page->add_button(TR("Cancel"), "cancel", get_color_theme().page_bg_color);

        std::string start_directory(directory_button->get_text());
        if(!directory_exists(start_directory))
            start_directory = get_existing_fallback_directory();

        auto file_chooser = std::make_unique<FileChooser>(start_directory, select_directory_page->get_inner_size());
        FileChooser *file_chooser_ptr = file_chooser.get();
        select_directory_page->add_widget(std::move(file_chooser));

        select_directory_page->on_click = [page_stack, directory_button, file_chooser_ptr](const std::string &id) {
            if(id == "save") {
                std::string selected_directory(file_chooser_ptr->get_current_directory());
                if(!directory_exists(selected_directory))
                    selected_directory = get_existing_fallback_directory();
                if(!selected_directory.empty())
                    directory_button->set_text(selected_directory);
                page_stack->pop();
            } else if(id == "cancel") {
                page_stack->pop();
            }
        };

        page_stack->push(std::move(select_directory_page));
    }

    std::unique_ptr<Button> create_directory_button(PageStack *page_stack, const std::string &directory, std::string page_name) {
        auto directory_button = std::make_unique<Button>(get_theme().body_font_desc.c_str(), directory.c_str(), mgl::vec2f(0.0f, 0.0f), mgl::Color(0, 0, 0, 120));
        Button *directory_button_ptr = directory_button.get();
        directory_button->on_click = [page_stack, directory_button_ptr, page_name = std::move(page_name)]() {
            open_directory_chooser(page_stack, directory_button_ptr, page_name);
        };
        return directory_button;
    }
}
