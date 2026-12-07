#include "../../include/gui/FileChooser.hpp"
#include "../../include/gui/Utils.hpp"
#include "../../include/Utils.hpp"
#include "../../include/Theme.hpp"
#include "../../include/Translation.hpp"

#include <mglpp/graphics/Sprite.hpp>
#include <mglpp/window/Window.hpp>
#include <mglpp/window/Event.hpp>
#include <mglpp/system/FloatRect.hpp>

#include <limits.h>
#ifdef _WIN32
#include "../../include/Win32Compat.hpp"
#include <cwchar>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif
#include <errno.h>
#include <string.h>
#include <algorithm>

namespace gsr {
#ifdef _WIN32
    static bool is_windows_virtual_directory(std::string_view directory) {
        return directory.empty() || directory == "Drives" || directory == "This PC" || directory == "PC";
    }

    static bool is_windows_drive_root(std::string_view path) {
        return (path.size() == 2 && path[1] == ':') ||
            (path.size() == 3 && path[1] == ':' && (path[2] == '\\' || path[2] == '/'));
    }
#endif

    static const float spacing_between_current_directory_and_content = 0.015f;
    static const int num_columns = 5;
    static const float content_padding_top_scale = 0.03f;
    static const float content_padding_bottom_scale = 0.03f;
    static const float content_padding_left_scale = 0.03f;
    static const float content_padding_right_scale = 0.03f;
    static const float content_margin_left_scale = 0.005f;
    static const float content_margin_right_scale = 0.005f;
    static const float folder_text_spacing_scale = 0.005f;

    FileChooserBody::FileChooserBody(FileChooser *file_chooser, mgl::vec2f size) :
        file_chooser(file_chooser), size(size), inner_size(size) {}

    bool FileChooserBody::on_event(mgl::Event &event, mgl::Window&, mgl::vec2f offset) {
        if(!visible)
            return true;

        if(event.type != mgl::Event::MouseButtonPressed || event.mouse_button.button != mgl::Mouse::Left)
            return true;

        const mgl::vec2f draw_pos = position + offset;
        std::vector<FolderLayout> item_layouts;
        compute_folder_layout(draw_pos, item_layouts);

        const mgl::vec2f mouse_pos((float)event.mouse_button.x, (float)event.mouse_button.y);
        int clicked_item = -1;
        for(int i = 0; i < (int)item_layouts.size(); ++i) {
            if(mgl::FloatRect(item_layouts[i].item_pos, item_layouts[i].item_size).contains(mouse_pos)) {
                clicked_item = i;
                break;
            }
        }

        if(clicked_item == -1) {
            selected_item = -1;
            times_clicked_within_timer = 0;
            return false;
        }

        const bool is_double_click = clicked_item == selected_item &&
            double_click_timer.get_elapsed_time_seconds() <= get_theme().double_click_timeout_seconds;

        times_clicked_within_timer = is_double_click ? times_clicked_within_timer + 1 : 1;
        selected_item = clicked_item;
        mouse_over_item = clicked_item;
        double_click_timer.restart();

        if(is_double_click) {
            times_clicked_within_timer = 0;
            const std::string folder_name(folders[clicked_item].text.get_string());
            file_chooser->open_subdirectory(folder_name);
        }

        return false;
    }

    mgl::vec2f FileChooserBody::compute_folder_layout(mgl::vec2f draw_pos, std::vector<FolderLayout> &layouts) const {
        layouts.clear();
        layouts.reserve(folders.size());

        const int content_padding_top = (int)(content_padding_top_scale * get_theme().window_height);
        const int content_padding_bottom = (int)(content_padding_bottom_scale * get_theme().window_height);
        const int content_padding_left = (int)(content_padding_left_scale * get_theme().window_height);
        const int content_padding_right = (int)(content_padding_right_scale * get_theme().window_height);

        const float folder_width = (int)((size.x - (content_padding_left + content_padding_right) * num_columns) / num_columns);
        const float width_per_item_after = content_padding_right + folder_width + content_padding_left;
        mgl::vec2f folder_pos = draw_pos + mgl::vec2f(content_padding_left, content_padding_top);
        bool end_is_newline = false;

        if(folders.empty()) {
            folder_pos.y += content_padding_bottom + folder_width;
            return folder_pos;
        }

        mgl::Sprite folder_sprite(&get_theme().folder_texture);
        folder_sprite.set_width((int)folder_width);
        const mgl::vec2f sprite_size = folder_sprite.get_size();

        for(int i = 0; i < (int)folders.size(); ++i) {
            FolderLayout layout;
            layout.item_pos = folder_pos - mgl::vec2f(content_padding_left, content_padding_top);
            layout.item_size = sprite_size + mgl::vec2f(content_padding_left + content_padding_right, content_padding_top + content_padding_bottom);
            layout.sprite_pos = (folder_pos - mgl::vec2f(0.0f, sprite_size.y * 0.3f)).floor();
            layout.sprite_size = sprite_size;
            layouts.push_back(layout);

            folder_pos.x += width_per_item_after;
            if(folder_pos.x + folder_width > draw_pos.x + size.x) {
                folder_pos.x = draw_pos.x + content_padding_left;
                folder_pos.y += content_padding_bottom + sprite_size.y + content_padding_top;
                if(i == (int)folders.size() - 1)
                    end_is_newline = true;
            }
        }

        if(!end_is_newline)
            folder_pos.y += content_padding_bottom + folder_width;

        return folder_pos;
    }

    void FileChooserBody::draw(mgl::Window &window, mgl::vec2f offset) {
        mouse_over_item = -1;

        if(!visible)
            return;

        const mgl::Scissor scissor = window.get_scissor();

        const mgl::vec2f draw_pos = position + offset;
        const mgl::vec2f mouse_pos = window.get_mouse_position().to_vec2f();

        std::vector<FolderLayout> item_layouts;
        const mgl::vec2f folder_end_pos = compute_folder_layout(draw_pos, item_layouts);

        for(int i = 0; i < (int)item_layouts.size(); ++i) {
            auto &folder = folders[i];
            const FolderLayout &layout = item_layouts[i];

            mgl::Sprite folder_sprite(&get_theme().folder_texture);
            folder_sprite.set_width((int)layout.sprite_size.x);
            folder_sprite.set_position(layout.sprite_pos);

            if(i == selected_item) {
                draw_rectangle(window, layout.item_pos, layout.item_size, get_color_theme().tint_color);
            }

            if(!has_parent_with_selected_child_widget() && mouse_over_item == -1 &&
                mouse_pos.x >= scissor.position.x && mouse_pos.x <= scissor.position.x + scissor.size.x &&
                mouse_pos.y >= scissor.position.y && mouse_pos.y <= scissor.position.y + scissor.size.y &&
                mgl::FloatRect(layout.item_pos, layout.item_size).contains(mouse_pos))
            {
                // mgl::Rectangle selected_item_background(item_size.floor());
                // selected_item_background.set_position(item_pos.floor());
                // selected_item_background.set_color(mgl::Color(20, 20, 20, 150));
                // window.draw(selected_item_background);
                const float border_scale = 0.0015f;
                draw_rectangle_outline(window, layout.item_pos.floor(), layout.item_size.floor(), get_color_theme().tint_color, border_scale * get_theme().window_height);
                mouse_over_item = i;
            }

            if(layout.item_pos.y + layout.item_size.y >= scissor.position.y && layout.item_pos.y < scissor.position.y + scissor.size.y) {
                window.draw(folder_sprite);

                // TODO: Dont allow text to go further left/right than item_pos (on the left side) and item_pos + item_size (on the right side).
                folder.text.set_wrap_width(layout.item_size.x);
                folder.text.set_max_rows(2);
                folder.text.set_position((folder_sprite.get_position() + mgl::vec2f(folder_sprite.get_size().x * 0.5f - folder.text.get_bounds().size.x * 0.5f, folder_sprite.get_size().y + folder_text_spacing_scale * get_theme().window_height)).floor());
                window.draw(folder.text);
            }
        }

        inner_size = mgl::vec2f(size.x, folder_end_pos.y - draw_pos.y);
    }

    void FileChooserBody::set_current_directory(std::string_view directory) {
        folders.clear();
        selected_item = -1;
        mouse_over_item = -1;

        std::string normalized_directory(directory);
#ifdef _WIN32
        for(char &c : normalized_directory) {
            if(c == '/')
                c = '\\';
        }

        if(is_windows_virtual_directory(normalized_directory)) {
            wchar_t drive_buffer[512]{};
            const DWORD drive_buffer_length = GetLogicalDriveStringsW((DWORD)(sizeof(drive_buffer) / sizeof(drive_buffer[0])), drive_buffer);
            if(drive_buffer_length > 0) {
                for(const wchar_t *drive = drive_buffer; *drive; drive += std::wcslen(drive) + 1) {
                    if(GetDriveTypeW(drive) == DRIVE_NO_ROOT_DIR)
                        continue;

                    const int utf8_length = WideCharToMultiByte(CP_UTF8, 0, drive, -1, nullptr, 0, nullptr, nullptr);
                    if(utf8_length <= 1)
                        continue;
                    std::string name((size_t)utf8_length - 1, '\0');
                    WideCharToMultiByte(CP_UTF8, 0, drive, -1, name.data(), utf8_length, nullptr, nullptr);
                    folders.push_back({mgl::Text(name, get_theme().body_font_desc.c_str()), 0});
                }
            } else {
                fprintf(stderr, "sgsr-ui error: failed to enumerate drives, error: %lu\n", (unsigned long)GetLastError());
            }
            return;
        }
#endif

        char path[4096];
        snprintf(path, sizeof(path), "%.*s", (int)normalized_directory.size(), normalized_directory.data());

#ifdef _WIN32
        const int wide_length = MultiByteToWideChar(CP_UTF8, 0, path, -1, nullptr, 0);
        if(wide_length <= 0) {
            fprintf(stderr, "sgsr-ui error: failed to open directory: %s\n", path);
            return;
        }
        std::wstring wide_path((size_t)wide_length, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, path, -1, wide_path.data(), wide_length);
        // wide_length includes the terminating NUL; drop it, otherwise the
        // appended "\*" ends up after an embedded NUL and the wildcard is ignored.
        wide_path.resize((size_t)wide_length - 1);

        std::wstring pattern = wide_path;
        if(!pattern.empty() && pattern.back() != L'\\' && pattern.back() != L'/')
            pattern += L'\\';
        pattern += L'*';

        WIN32_FIND_DATAW find_data{};
        HANDLE find_handle = FindFirstFileW(pattern.c_str(), &find_data);
        if(find_handle == INVALID_HANDLE_VALUE) {
            fprintf(stderr, "sgsr-ui error: failed to open directory: %s, error: %lu\n", path, (unsigned long)GetLastError());
            return;
        }

        do {
            if(!(find_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                continue;
            if((find_data.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) || find_data.cFileName[0] == L'.')
                continue;

            const int utf8_length = WideCharToMultiByte(CP_UTF8, 0, find_data.cFileName, -1, nullptr, 0, nullptr, nullptr);
            if(utf8_length <= 1)
                continue;
            std::string name((size_t)utf8_length - 1, '\0');
            WideCharToMultiByte(CP_UTF8, 0, find_data.cFileName, -1, name.data(), utf8_length, nullptr, nullptr);

            const ULARGE_INTEGER file_time{{find_data.ftLastWriteTime.dwLowDateTime, find_data.ftLastWriteTime.dwHighDateTime}};
            const time_t last_modified = (time_t)((file_time.QuadPart - 116444736000000000ULL) / 10000000ULL);
            folders.push_back({mgl::Text(name, get_theme().body_font_desc.c_str()), last_modified});
        } while(FindNextFileW(find_handle, &find_data));
        FindClose(find_handle);
#else
        DIR *d = opendir(path);
        if(!d) {
            fprintf(stderr, "sgsr-ui error: failed to open directory: %s, error: %s\n", path, strerror(errno));
            return;
        }

        struct dirent *dir = NULL;
        char filepath[PATH_MAX];
        while((dir = readdir(d)) != NULL) {
            /* Ignore hidden files */
            if(dir->d_name[0] == '.')
                continue;

            snprintf(filepath, sizeof(filepath), "%s/%s", path, dir->d_name);

            struct stat st;
            if(stat(filepath, &st) == -1)
                continue;

            if(!S_ISDIR(st.st_mode))
                continue;

            folders.push_back({mgl::Text(dir->d_name, get_theme().body_font_desc.c_str()), st.st_mtim.tv_sec});
        }

        closedir(d);
#endif

        std::sort(folders.begin(), folders.end(), [](const Folder &folder_a, const Folder &folder_b) {
            return folder_a.last_modified_seconds > folder_b.last_modified_seconds;
        });
    }

    mgl::vec2f FileChooserBody::get_size() {
        if(!visible)
            return {0.0f, 0.0f};

        return size;
    }

    mgl::vec2f FileChooserBody::get_inner_size() {
        if(!visible)
            return {0.0f, 0.0f};

        return inner_size;
    }

    void FileChooserBody::set_size(mgl::vec2f size) {
        this->size = size;
    }

    FileChooser::FileChooser(std::string_view start_directory, mgl::vec2f size) :
        size(size),
        navigation_bar(start_directory, size.x),
        scrollable_page(size),
        last_valid_directory(start_directory)
    {
        navigation_bar.parent_widget = this;
        navigation_bar.on_navigate_up = [this]() {
            open_parent_directory();
        };

        auto file_chooser_body = std::make_unique<FileChooserBody>(this, size);
        file_chooser_body_ptr = file_chooser_body.get();
        scrollable_page.add_widget(std::move(file_chooser_body));
        set_current_directory(start_directory);
    }

    bool FileChooser::on_event(mgl::Event &event, mgl::Window &window, mgl::vec2f offset) {
        if(!visible)
            return true;

        const mgl::vec2f draw_pos_start = position + offset;
        if(!navigation_bar.on_event(event, window, draw_pos_start))
            return false;

        const mgl::vec2f body_pos = (draw_pos_start + mgl::vec2f(0.0f, navigation_bar.get_size().y + spacing_between_current_directory_and_content * get_theme().window_height)).floor();
        if(!scrollable_page.on_event(event, window, body_pos))
            return false;

        if(event.type == mgl::Event::MouseButtonPressed || event.type == mgl::Event::MouseButtonReleased) {
            const mgl::vec2f mouse_pos((float)event.mouse_button.x, (float)event.mouse_button.y);
            if(mgl::FloatRect(draw_pos_start, size).contains(mouse_pos))
                return false;
        }

        return true;
    }

    void FileChooser::draw(mgl::Window &window, mgl::vec2f offset) {
        if(!visible)
            return;

        const mgl::vec2f draw_pos_start = position + offset;
        mgl::vec2f draw_pos = draw_pos_start;
        draw_pos += mgl::vec2f(0.0f, navigation_bar.get_size().y + spacing_between_current_directory_and_content * get_theme().window_height);
        const mgl::vec2f body_size = mgl::vec2f(size.x, size.y - (draw_pos.y - draw_pos_start.y)).floor();
        scrollable_page.set_size(body_size);
        file_chooser_body_ptr->set_size(scrollable_page.get_inner_size());

        draw_rectangle(window, draw_pos, scrollable_page.get_inner_size(), mgl::Color(0, 0, 0, 120));

        navigation_bar.set_width(file_chooser_body_ptr->get_size().x);
        navigation_bar.draw(window, draw_pos_start);

        scrollable_page.draw(window, draw_pos.floor());
    }

    mgl::vec2f FileChooser::get_size() {
        if(!visible)
            return {0.0f, 0.0f};

        return size;
    }

    void FileChooser::set_current_directory(std::string_view directory) {
#ifdef _WIN32
        const bool show_drives = is_windows_virtual_directory(directory);
#else
        const bool show_drives = false;
#endif

        showing_drives = show_drives;
        if(show_drives) {
            navigation_bar.set_text(TR("This PC"));
            file_chooser_body_ptr->set_current_directory("");
#ifdef _WIN32
            if(is_windows_virtual_directory(last_valid_directory))
                last_valid_directory.clear();
#endif
        } else {
            navigation_bar.set_text(directory);
            file_chooser_body_ptr->set_current_directory(directory);
            if(directory.empty())
                last_valid_directory.clear();
            else
                last_valid_directory.assign(directory.data(), directory.size());
        }
        scrollable_page.reset_scroll();
    }

    void FileChooser::open_subdirectory(std::string_view name) {
#ifdef _WIN32
        if(showing_drives) {
            const std::string drive_directory(name);
            set_current_directory(drive_directory);
            return;
        }
#endif

        const std::string current_dir(navigation_bar.get_text());
        const std::string name_str(name);
        std::string filepath;
        if(current_dir == "/") {
            filepath = "/" + name_str;
        } else if(current_dir.size() == 3 && current_dir[1] == ':' && (current_dir[2] == '\\' || current_dir[2] == '/')) {
            filepath = current_dir + name_str;
        } else if(!current_dir.empty() && (current_dir.back() == '\\' || current_dir.back() == '/')) {
            filepath = current_dir + name_str;
        } else {
            filepath = current_dir + "/" + name_str;
        }
#ifdef _WIN32
        for(char &c : filepath) {
            if(c == '/')
                c = '\\';
        }
#endif
        set_current_directory(filepath);
    }

    void FileChooser::open_parent_directory() {
#ifdef _WIN32
        if(showing_drives)
            return;

        if(is_windows_drive_root(navigation_bar.get_text())) {
            set_current_directory("");
            return;
        }
#endif

        set_current_directory(get_parent_directory(navigation_bar.get_text()));
    }

    std::string_view FileChooser::get_current_directory() const {
        if(showing_drives)
            return std::string_view(last_valid_directory);
        return navigation_bar.get_text();
    }
}
