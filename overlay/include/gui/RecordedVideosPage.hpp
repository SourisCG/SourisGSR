#pragma once

#include "StaticPage.hpp"
#include "VideoEditorContext.hpp"
#include "../RecordedVideos.hpp"

#include <array>
#include <stdint.h>
#include <string>
#include <string_view>
#include <vector>

namespace gsr {
    class PageStack;
    class ScrollablePage;
    class RecordedVideoGrid;
    class RadioButton;
    class NavigationBar;
    class List;
    class Label;

    class RecordedVideosPage : public StaticPage {
    public:
        RecordedVideosPage(PageStack *page_stack, VideoEditorContext video_editor_context);
        RecordedVideosPage(const RecordedVideosPage&) = delete;
        RecordedVideosPage& operator=(const RecordedVideosPage&) = delete;

        void draw(mgl::Window &window, mgl::vec2f offset) override;
    private:
        enum class Tab {
            ALL,
            GAMES,
            OTHER
        };

        static Tab tab_from_id(std::string_view id);

        std::unique_ptr<Widget> create_content(PageStack *page_stack);
        std::unique_ptr<RadioButton> create_tabs();
        std::unique_ptr<ScrollablePage> create_video_grid(PageStack *page_stack);

        void load_videos();
        void select_tab(Tab new_tab);
        void open_game(const std::string &game_title);
        void close_game();

        void show_current_view();
        bool set_video_grid_items();
        bool is_video_in_view(const RecordedVideo &video) const;
        const char* get_no_videos_text() const;
        mgl::vec2f get_video_grid_page_size();
    private:
        VideoEditorContext video_editor_context;
        mgl::vec2f content_size;
        uint64_t loaded_videos_change_counter = 0;
        std::vector<RecordedVideo> videos;

        Tab tab = Tab::ALL;
        std::string open_game_title;
        std::array<int, 3> tab_scroll_y{};

        List *content_list_ptr = nullptr;
        RadioButton *tabs_ptr = nullptr;
        NavigationBar *navigation_bar_ptr = nullptr;
        ScrollablePage *scrollable_page_ptr = nullptr;
        RecordedVideoGrid *video_grid_ptr = nullptr;
        Label *no_videos_label_ptr = nullptr;
    };
}
