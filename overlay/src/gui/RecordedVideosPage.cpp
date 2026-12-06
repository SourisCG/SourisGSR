#include "../../include/gui/RecordedVideosPage.hpp"
#include "../../include/gui/RecordedVideoGrid.hpp"
#include "../../include/gui/RenderJobsPage.hpp"
#include "../../include/gui/VideoEditorPage.hpp"
#include "../../include/gui/ScrollablePage.hpp"
#include "../../include/gui/NavigationBar.hpp"
#include "../../include/gui/RadioButton.hpp"
#include "../../include/gui/GsrPage.hpp"
#include "../../include/gui/PageStack.hpp"
#include "../../include/gui/Label.hpp"
#include "../../include/gui/List.hpp"
#include "../../include/RecordedVideos.hpp"
#include "../../include/Config.hpp"
#include "../../include/Utils.hpp"
#include "../../include/Theme.hpp"
#include "../../include/Translation.hpp"

#include <algorithm>
#include <iterator>

namespace gsr {
    static const float delete_page_spacing_scale = 0.012f;

    static std::unique_ptr<Label> create_wrapped_label(const char *font_desc, const char *text, mgl::Color color, float width) {
        auto label = std::make_unique<Label>(font_desc, text, color);
        label->set_wrap_width((int)width);
        return label;
    }

    static void open_delete_video_page(PageStack *page_stack, const std::string &video_filepath) {
        auto delete_page = std::make_unique<GsrPage>(TR("Video editor"), "");
        delete_page->set_icon(&get_theme().video_editor_texture);
        delete_page->add_button(TR("Delete"), "delete", get_color_theme().tint_color);
        delete_page->add_button(TR("Cancel"), "cancel", get_color_theme().page_bg_color);

        const char *body_font = get_theme().body_font_desc.c_str();
        const float width = delete_page->get_inner_size().x;
        const mgl::Color text_color = get_color_theme().text_color;
        auto error_label = std::make_unique<Label>(body_font, "", mgl::Color(255, 0, 0));
        Label *error_label_ptr = error_label.get();

        auto content = std::make_unique<List>(List::Orientation::VERTICAL);
        content->set_spacing(delete_page_spacing_scale);
        content->add_widget(std::make_unique<Label>(get_theme().title_font_desc.c_str(), TR("Delete video"), text_color));
        content->add_widget(create_wrapped_label(body_font, filepath_get_filename(video_filepath.c_str()).c_str(), text_color, width));
        content->add_widget(create_wrapped_label(body_font, TR("Are you sure you want to delete this video? This can't be undone."), text_color, width));
        content->add_widget(std::move(error_label));
        delete_page->add_widget(std::move(content));

        delete_page->on_click = [page_stack, video_filepath, error_label_ptr](const std::string &id) {
            if(id == "delete" && !delete_recorded_video(video_filepath)) {
                error_label_ptr->set_text(TR("Failed to delete the video"));
                return;
            }
            page_stack->pop();
        };
        page_stack->push(std::move(delete_page));
    }

    RecordedVideosPage::RecordedVideosPage(PageStack *page_stack, VideoEditorContext video_editor_context) :
        StaticPage(mgl::vec2f(get_theme().window_width, get_theme().window_height).floor()),
        video_editor_context(std::move(video_editor_context))
    {
        auto content_page = std::make_unique<GsrPage>(TR("Video editor"), "");
        content_page->set_icon(&get_theme().video_editor_texture);
        content_page->add_button(TR("Back"), "back", get_color_theme().page_bg_color);
        content_page->add_button(TR("Render jobs"), "render_jobs", get_color_theme().page_bg_color);
        content_page->on_click = [this, page_stack](const std::string &id) {
            if(id == "back")
                page_stack->pop();
            else if(id == "render_jobs")
                page_stack->push(std::make_unique<RenderJobsPage>(page_stack, this->video_editor_context.editor_jobs, this->video_editor_context.thumbnailer_program_path));
        };
        content_size = content_page->get_inner_size();
        content_page->add_widget(create_content(page_stack));
        add_widget(std::move(content_page));

        load_videos();
    }

    void RecordedVideosPage::draw(mgl::Window &window, mgl::vec2f offset) {
        if(get_recorded_videos_change_counter() != loaded_videos_change_counter)
            load_videos();
        StaticPage::draw(window, offset);
    }

    RecordedVideosPage::Tab RecordedVideosPage::tab_from_id(std::string_view id) {
        if(id == "games")
            return Tab::GAMES;
        if(id == "other")
            return Tab::OTHER;
        return Tab::ALL;
    }

    std::unique_ptr<Widget> RecordedVideosPage::create_content(PageStack *page_stack) {
        auto scrollable_page = create_video_grid(page_stack);

        auto navigation_bar = std::make_unique<NavigationBar>("", scrollable_page->get_inner_size().x);
        navigation_bar->on_navigate_up = [this]() {
            close_game();
        };
        navigation_bar_ptr = navigation_bar.get();

        auto no_videos_label = std::make_unique<Label>(get_theme().body_font_desc.c_str(), "", get_color_theme().text_color);
        no_videos_label->set_horizontal_alignment(Widget::Alignment::CENTER);
        no_videos_label_ptr = no_videos_label.get();

        auto content_list = std::make_unique<List>(List::Orientation::VERTICAL);
        content_list->add_widget(create_tabs());
        content_list->add_widget(std::move(navigation_bar));
        content_list->add_widget(std::move(scrollable_page));
        content_list->add_widget(std::move(no_videos_label));
        content_list_ptr = content_list.get();
        return content_list;
    }

    std::unique_ptr<RadioButton> RecordedVideosPage::create_tabs() {
        auto tabs = std::make_unique<RadioButton>(get_theme().body_font_desc.c_str(), RadioButton::Orientation::HORIZONTAL);
        tabs->add_item(TR("All"), "all");
        tabs->add_item(TR("Games"), "games");
        tabs->add_item(TR("Other"), "other");
        tabs->set_horizontal_alignment(Widget::Alignment::CENTER);
        tabs->set_selected_item(video_editor_context.config->video_editor_config.recorded_videos_tab, false);
        tab = tab_from_id(tabs->get_selected_id());

        tabs->on_selection_changed = [this](std::string_view, std::string_view id) {
            select_tab(tab_from_id(id));
            video_editor_context.config->video_editor_config.recorded_videos_tab = std::string(id);
            save_config(*video_editor_context.config);
            return true;
        };
        tabs_ptr = tabs.get();
        return tabs;
    }

    std::unique_ptr<ScrollablePage> RecordedVideosPage::create_video_grid(PageStack *page_stack) {
        auto scrollable_page = std::make_unique<ScrollablePage>(content_size);
        auto video_grid = std::make_unique<RecordedVideoGrid>(scrollable_page->get_inner_size(), video_editor_context.thumbnailer_program_path);
        video_grid->on_select = [this, page_stack](const RecordedVideo &video) {
            page_stack->push(std::make_unique<VideoEditorPage>(page_stack, video_editor_context, video));
        };
        video_grid->on_delete = [page_stack](const RecordedVideo &video) {
            open_delete_video_page(page_stack, video.filepath);
        };
        video_grid->on_select_game = [this](const RecordedGame &game) {
            open_game(game.title);
        };

        scrollable_page_ptr = scrollable_page.get();
        video_grid_ptr = video_grid.get();
        scrollable_page->add_widget(std::move(video_grid));
        return scrollable_page;
    }

    void RecordedVideosPage::load_videos() {
        loaded_videos_change_counter = get_recorded_videos_change_counter();
        videos = get_existing_recorded_videos_newest_first();

        const bool open_game_has_videos = std::any_of(videos.begin(), videos.end(), [this](const RecordedVideo &video) {
            return video.game_title == open_game_title;
        });
        if(!open_game_title.empty() && !open_game_has_videos)
            close_game();
        else
            show_current_view();
    }

    void RecordedVideosPage::select_tab(Tab new_tab) {
        if(open_game_title.empty())
            tab_scroll_y[(size_t)tab] = scrollable_page_ptr->get_scroll_target_y();

        tab = new_tab;
        open_game_title.clear();
        show_current_view();
        scrollable_page_ptr->set_scroll(tab_scroll_y[(size_t)tab]);
    }

    void RecordedVideosPage::open_game(const std::string &game_title) {
        tab_scroll_y[(size_t)Tab::GAMES] = scrollable_page_ptr->get_scroll_target_y();
        open_game_title = game_title;
        show_current_view();
        scrollable_page_ptr->reset_scroll();
    }

    void RecordedVideosPage::close_game() {
        open_game_title.clear();
        show_current_view();
        scrollable_page_ptr->set_scroll(tab_scroll_y[(size_t)Tab::GAMES]);
    }

    void RecordedVideosPage::show_current_view() {
        const bool has_items = set_video_grid_items();
        navigation_bar_ptr->set_text(open_game_title);
        navigation_bar_ptr->set_visible(!open_game_title.empty());
        scrollable_page_ptr->set_visible(has_items);
        scrollable_page_ptr->set_size(get_video_grid_page_size());
        no_videos_label_ptr->set_text(get_no_videos_text());
        no_videos_label_ptr->set_visible(!has_items);
    }

    bool RecordedVideosPage::set_video_grid_items() {
        if(tab == Tab::GAMES && open_game_title.empty()) {
            std::vector<RecordedGame> games = get_recorded_games_newest_first(videos);
            const bool has_games = !games.empty();
            video_grid_ptr->set_games(std::move(games));
            return has_games;
        }

        std::vector<RecordedVideo> view_videos;
        std::copy_if(videos.begin(), videos.end(), std::back_inserter(view_videos), [this](const RecordedVideo &video) {
            return is_video_in_view(video);
        });
        const bool has_videos = !view_videos.empty();
        video_grid_ptr->set_videos(std::move(view_videos));
        return has_videos;
    }

    bool RecordedVideosPage::is_video_in_view(const RecordedVideo &video) const {
        switch(tab) {
            case Tab::ALL:   return true;
            case Tab::GAMES: return video.game_title == open_game_title;
            case Tab::OTHER: return video.game_title.empty();
        }
        return true;
    }

    const char* RecordedVideosPage::get_no_videos_text() const {
        switch(tab) {
            case Tab::ALL:   return TR("No videos have been recorded yet");
            case Tab::GAMES: return TR("No videos of games have been recorded yet");
            case Tab::OTHER: return TR("No videos outside of games have been recorded yet");
        }
        return TR("No videos have been recorded yet");
    }

    mgl::vec2f RecordedVideosPage::get_video_grid_page_size() {
        const float spacing = content_list_ptr->get_spacing();
        float height = content_size.y - tabs_ptr->get_size().y - spacing;
        if(navigation_bar_ptr->is_visible())
            height -= navigation_bar_ptr->get_size().y + spacing;
        return mgl::vec2f(content_size.x, std::max(0.0f, height)).floor();
    }
}
