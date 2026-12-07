#include "../../include/gui/RecordedVideoGrid.hpp"
#include "../../include/gui/Utils.hpp"
#include "../../include/Utils.hpp"
#include "../../include/Theme.hpp"
#include "../../include/Translation.hpp"

#include <mglpp/graphics/Sprite.hpp>
#include <mglpp/window/Event.hpp>
#include <mglpp/system/FloatRect.hpp>

#include <algorithm>
#include <cmath>
#include <time.h>
#ifdef _WIN32
#include "../../include/Win32Compat.hpp"
#endif

namespace gsr {
    static const int num_columns = 4;
    static const int max_name_rows = 2;
    static const float spacing_scale = 0.015f;
    static const float text_padding_scale = 0.006f;
    static const float border_scale = 0.0015f;
    static const float play_icon_height_scale = 0.3f;
    static const int num_preloaded_thumbnail_rows = 1;
    static const uint8_t date_text_alpha = 150;
    static const float type_icon_height_scale = 0.8f;
    static const float delete_icon_height_scale = 0.7f;
    static const mgl::Color thumbnail_label_background_color(0, 0, 0, 180);
    static const mgl::Color delete_button_hover_color(200, 40, 40, 220);

    static mgl::Color get_date_color() {
        mgl::Color date_color = get_color_theme().text_color;
        date_color.a = date_text_alpha;
        return date_color;
    }

    static mgl::Texture* get_video_type_icon(RecordedVideoType type) {
        switch(type) {
            case RecordedVideoType::REPLAY:  return &get_theme().replay_icon_texture;
            case RecordedVideoType::REGULAR: return &get_theme().record_icon_texture;
            case RecordedVideoType::STREAM:  return &get_theme().stream_icon_texture;
            case RecordedVideoType::EDIT:    return &get_theme().video_editor_icon_texture;
        }
        return &get_theme().record_icon_texture;
    }

    static std::string format_date(time_t timestamp) {
        struct tm time_info;
        localtime_r(&timestamp, &time_info);
        char date[64];
        strftime(date, sizeof(date), "%Y-%m-%d %H:%M", &time_info);
        return date;
    }

    static std::string format_num_videos(int num_videos) {
        return num_videos == 1 ? TRF("%d video", num_videos) : TRF("%d videos", num_videos);
    }

    static mgl::Text create_text(const std::string &str, mgl::Color color) {
        mgl::Text text(str, get_theme().body_font_desc.c_str());
        text.set_color(color);
        return text;
    }

    const RecordedVideo& RecordedVideoGrid::Item::get_video() const {
        const RecordedGame *game = std::get_if<RecordedGame>(&content);
        return game ? game->newest_video : std::get<RecordedVideo>(content);
    }

    RecordedVideoGrid::RecordedVideoGrid(mgl::vec2f size, std::string thumbnailer_program_path) :
        size(size),
        thumbnails(std::move(thumbnailer_program_path))
    {
        text_line_height = mgl::Text("Ag", get_theme().body_font_desc.c_str()).get_bounds().size.y;
    }

    template <typename Content>
    void RecordedVideoGrid::set_items(std::vector<Content> contents) {
        items.clear();
        items.reserve(contents.size());
        for(Content &content : contents) {
            items.push_back({std::move(content), std::nullopt});
        }
        thumbnail_rows = RowRange();
    }

    void RecordedVideoGrid::set_videos(std::vector<RecordedVideo> videos) {
        set_items(std::move(videos));
    }

    void RecordedVideoGrid::set_games(std::vector<RecordedGame> games) {
        set_items(std::move(games));
    }

    bool RecordedVideoGrid::on_event(mgl::Event &event, mgl::Window&, mgl::vec2f offset) {
        if(!visible)
            return true;

        if(event.type != mgl::Event::MouseButtonPressed || event.mouse_button.button != mgl::Mouse::Left)
            return true;

        const Layout layout = get_layout();
        const mgl::vec2f grid_pos = position + offset;
        const mgl::vec2f mouse_pos(event.mouse_button.x, event.mouse_button.y);
        const int index = get_item_index_at(grid_pos, mouse_pos, layout);
        if(index == -1)
            return true;

        if(const RecordedGame *game = std::get_if<RecordedGame>(&items[index].content)) {
            const RecordedGame selected_game = *game;
            if(on_select_game)
                on_select_game(selected_game);
            return false;
        }

        const RecordedVideo video = std::get<RecordedVideo>(items[index].content);
        const bool delete_clicked = get_delete_button_rect(get_item_position(grid_pos, index, layout), layout).contains(mouse_pos);
        const std::function<void(const RecordedVideo&)> &callback = delete_clicked ? on_delete : on_select;
        if(callback)
            callback(video);
        return false;
    }

    void RecordedVideoGrid::draw(mgl::Window &window, mgl::vec2f offset) {
        if(!visible)
            return;

        const Layout layout = get_layout();
        const mgl::vec2f grid_pos = position + offset;
        const mgl::Scissor scissor = window.get_scissor();

        const float row_stride = layout.item_height + layout.spacing;
        const float visible_top = scissor.position.y - (grid_pos.y + layout.spacing);
        const float visible_bottom = visible_top + scissor.size.y;
        const int first_visible_row = std::max(0, (int)std::floor(visible_top / row_stride));
        const int last_visible_row = std::min(layout.num_rows - 1, (int)std::floor(visible_bottom / row_stride));
        update_wanted_thumbnails({first_visible_row, last_visible_row}, layout);
        thumbnails.update();

        const int first_index = first_visible_row * num_columns;
        const int end_index = std::min((int)items.size(), (last_visible_row + 1) * num_columns);
        const int hovered_index = get_hovered_item_index(window, grid_pos, scissor, layout);
        const mgl::vec2f mouse_pos = window.get_mouse_position().to_vec2f();
        for(int i = first_index; i < end_index; ++i) {
            draw_item(window, items[i], get_item_position(grid_pos, i, layout), layout, i == hovered_index, mouse_pos);
        }
    }

    mgl::vec2f RecordedVideoGrid::get_size() {
        if(!visible)
            return {0.0f, 0.0f};

        return size;
    }

    mgl::vec2f RecordedVideoGrid::get_inner_size() {
        if(!visible)
            return {0.0f, 0.0f};

        const Layout layout = get_layout();
        return mgl::vec2f(size.x, layout.spacing + layout.num_rows * (layout.item_height + layout.spacing));
    }

    RecordedVideoGrid::Layout RecordedVideoGrid::get_layout() const {
        Layout layout;
        layout.spacing = (int)(spacing_scale * get_theme().window_height);
        layout.text_padding = (int)(text_padding_scale * get_theme().window_height);
        layout.item_width = (int)((size.x - layout.spacing * (num_columns + 1)) / num_columns);
        layout.thumbnail_height = (int)(layout.item_width * thumbnail_height_to_width_ratio);
        layout.item_height = (int)(layout.thumbnail_height + layout.text_padding * 3.0f + text_line_height * (max_name_rows + 1));
        layout.num_rows = ((int)items.size() + num_columns - 1) / num_columns;
        return layout;
    }

    mgl::vec2f RecordedVideoGrid::get_item_position(mgl::vec2f grid_pos, int index, const Layout &layout) const {
        const int row = index / num_columns;
        const int column = index % num_columns;
        return grid_pos + mgl::vec2f(
            layout.spacing + column * (layout.item_width + layout.spacing),
            layout.spacing + row * (layout.item_height + layout.spacing));
    }

    int RecordedVideoGrid::get_item_index_at(mgl::vec2f grid_pos, mgl::vec2f point, const Layout &layout) const {
        const mgl::vec2f local_pos = point - grid_pos - mgl::vec2f(layout.spacing, layout.spacing);
        if(local_pos.x < 0.0f || local_pos.y < 0.0f)
            return -1;

        const float column_stride = layout.item_width + layout.spacing;
        const float row_stride = layout.item_height + layout.spacing;
        const int column = (int)(local_pos.x / column_stride);
        const int row = (int)(local_pos.y / row_stride);
        const bool inside_item = local_pos.x - column * column_stride < layout.item_width
            && local_pos.y - row * row_stride < layout.item_height;

        const int index = row * num_columns + column;
        if(column >= num_columns || !inside_item || index >= (int)items.size())
            return -1;
        return index;
    }

    int RecordedVideoGrid::get_hovered_item_index(mgl::Window &window, mgl::vec2f grid_pos, mgl::Scissor scissor, const Layout &layout) const {
        if(has_parent_with_selected_child_widget())
            return -1;

        const mgl::vec2f mouse_pos = window.get_mouse_position().to_vec2f();
        const bool mouse_inside_visible_area = mgl::FloatRect(scissor.position.to_vec2f(), scissor.size.to_vec2f()).contains(mouse_pos);
        return mouse_inside_visible_area ? get_item_index_at(grid_pos, mouse_pos, layout) : -1;
    }

    mgl::FloatRect RecordedVideoGrid::get_delete_button_rect(mgl::vec2f item_pos, const Layout &layout) const {
        const float margin = std::floor(layout.text_padding * 0.5f);
        const float button_size = std::floor(text_line_height + layout.text_padding);
        return mgl::FloatRect(item_pos + mgl::vec2f(layout.item_width - button_size - margin, margin), mgl::vec2f(button_size, button_size));
    }

    void RecordedVideoGrid::add_row_video_filepaths(int row, const Layout &layout, std::vector<std::string> &video_filepaths) const {
        if(row < 0 || row >= layout.num_rows)
            return;

        const int end_index = std::min((int)items.size(), (row + 1) * num_columns);
        for(int i = row * num_columns; i < end_index; ++i) {
            video_filepaths.push_back(items[i].get_video().filepath);
        }
    }

    void RecordedVideoGrid::update_wanted_thumbnails(RowRange visible_rows, const Layout &layout) {
        if(visible_rows.first == thumbnail_rows.first && visible_rows.last == thumbnail_rows.last)
            return;

        thumbnail_rows = visible_rows;
        wanted_thumbnail_video_filepaths.clear();
        for(int row = visible_rows.first; row <= visible_rows.last; ++row) {
            add_row_video_filepaths(row, layout, wanted_thumbnail_video_filepaths);
        }
        for(int i = 1; i <= num_preloaded_thumbnail_rows; ++i) {
            add_row_video_filepaths(visible_rows.last + i, layout, wanted_thumbnail_video_filepaths);
            add_row_video_filepaths(visible_rows.first - i, layout, wanted_thumbnail_video_filepaths);
        }
        thumbnails.set_wanted_thumbnails(wanted_thumbnail_video_filepaths);
    }

    void RecordedVideoGrid::create_item_texts_if_needed(Item &item, const Layout &layout) {
        if(item.texts)
            return;

        const RecordedVideo &video = item.get_video();
        const RecordedGame *game = std::get_if<RecordedGame>(&item.content);
        const mgl::Color text_color = get_color_theme().text_color;
        ItemTexts &texts = item.texts.emplace(ItemTexts{
            create_text(game ? game->title : filepath_get_filename(video.filepath.c_str()), text_color),
            create_text(format_date(video.timestamp), get_date_color()),
            std::nullopt,
            std::nullopt
        });

        const int wrap_width = (int)(layout.item_width - layout.text_padding * 2.0f);
        texts.name.set_wrap_width(wrap_width);
        texts.name.set_max_rows(max_name_rows);
        texts.date.set_wrap_width(wrap_width);
        texts.date.set_max_rows(1);

        if(game) {
            texts.top_left_label = create_text(format_num_videos(game->num_videos), text_color);
            return;
        }

        if(video.file_size >= 0)
            texts.top_left_label = create_text(format_mebibytes(bytes_to_mebibytes(video.file_size), 1), text_color);
        if(video.duration_seconds)
            texts.bottom_right_label = create_text(format_duration(*video.duration_seconds), text_color);
    }

    void RecordedVideoGrid::draw_thumbnail(mgl::Window &window, const Item &item, mgl::vec2f item_pos, mgl::vec2f thumbnail_size, bool hovered) {
        draw_rectangle(window, item_pos, thumbnail_size, mgl::Color(0, 0, 0, 200));

        mgl::Texture *thumbnail = thumbnails.get_thumbnail(item.get_video().filepath);
        if(thumbnail)
            draw_texture_fit(window, thumbnail, item_pos, thumbnail_size);

        const bool is_game = std::holds_alternative<RecordedGame>(item.content);
        if(is_game || !hovered)
            return;

        mgl::Sprite play_icon(&get_theme().play_texture);
        play_icon.set_height((int)(thumbnail_size.y * play_icon_height_scale));
        play_icon.set_position((item_pos + (thumbnail_size - play_icon.get_size()) * 0.5f).floor());
        window.draw(play_icon);
    }

    void RecordedVideoGrid::draw_thumbnail_label(mgl::Window &window, mgl::Text &text, mgl::vec2f item_pos, const Layout &layout, ThumbnailCorner corner) {
        const mgl::vec2f padding = mgl::vec2f(layout.text_padding, layout.text_padding * 0.5f).floor();
        const mgl::vec2f margin(padding.y, padding.y);
        const mgl::vec2f background_size = (mgl::vec2f(text.get_bounds().size.x, text_line_height) + padding * 2.0f).floor();
        const mgl::vec2f background_pos = corner == ThumbnailCorner::TOP_LEFT
            ? item_pos + margin
            : (item_pos + mgl::vec2f(layout.item_width, layout.thumbnail_height) - background_size - margin).floor();
        draw_rectangle(window, background_pos, background_size, thumbnail_label_background_color);
        text.set_position(background_pos + padding);
        window.draw(text);
    }

    void RecordedVideoGrid::draw_delete_button(mgl::Window &window, mgl::vec2f item_pos, const Layout &layout, mgl::vec2f mouse_pos) {
        const mgl::FloatRect rect = get_delete_button_rect(item_pos, layout);
        draw_rectangle(window, rect.position, rect.size, rect.contains(mouse_pos) ? delete_button_hover_color : thumbnail_label_background_color);

        mgl::Sprite trash_icon(&get_theme().trash_texture);
        trash_icon.set_height((int)(rect.size.y * delete_icon_height_scale));
        trash_icon.set_position((rect.position + (rect.size - trash_icon.get_size()) * 0.5f).floor());
        window.draw(trash_icon);
    }

    void RecordedVideoGrid::draw_item(mgl::Window &window, Item &item, mgl::vec2f item_pos, const Layout &layout, bool hovered, mgl::vec2f mouse_pos) {
        const bool is_game = std::holds_alternative<RecordedGame>(item.content);
        const mgl::vec2f item_size(layout.item_width, layout.item_height);
        const mgl::vec2f thumbnail_size(layout.item_width, layout.thumbnail_height);
        draw_rectangle(window, item_pos, item_size, mgl::Color(0, 0, 0, 120));
        draw_thumbnail(window, item, item_pos, thumbnail_size, hovered);

        create_item_texts_if_needed(item, layout);
        ItemTexts &texts = *item.texts;
        if(texts.top_left_label)
            draw_thumbnail_label(window, *texts.top_left_label, item_pos, layout, ThumbnailCorner::TOP_LEFT);
        if(texts.bottom_right_label)
            draw_thumbnail_label(window, *texts.bottom_right_label, item_pos, layout, ThumbnailCorner::BOTTOM_RIGHT);
        if(hovered && !is_game)
            draw_delete_button(window, item_pos, layout, mouse_pos);

        const mgl::vec2f name_pos = item_pos + mgl::vec2f(layout.text_padding, layout.thumbnail_height + layout.text_padding);
        texts.name.set_position(name_pos.floor());
        window.draw(texts.name);

        const mgl::vec2f date_row_pos = name_pos + mgl::vec2f(0.0f, text_line_height * max_name_rows + layout.text_padding);
        mgl::Sprite type_icon(is_game ? &get_theme().folder_texture : get_video_type_icon(item.get_video().type));
        type_icon.set_height((int)(text_line_height * type_icon_height_scale));
        type_icon.set_color(get_date_color());
        type_icon.set_position((date_row_pos + mgl::vec2f(0.0f, (text_line_height - type_icon.get_size().y) * 0.5f)).floor());
        window.draw(type_icon);

        texts.date.set_position((date_row_pos + mgl::vec2f(type_icon.get_size().x + layout.text_padding, 0.0f)).floor());
        window.draw(texts.date);

        if(hovered)
            draw_rectangle_outline(window, item_pos, item_size, get_color_theme().tint_color, std::max(1.0f, border_scale * get_theme().window_height));
    }
}
