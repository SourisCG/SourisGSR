#pragma once

#include "Widget.hpp"
#include "../RecordedVideos.hpp"
#include "../VideoThumbnails.hpp"

#include <mglpp/graphics/Text.hpp>
#include <mglpp/window/Window.hpp>
#include <mglpp/system/FloatRect.hpp>

#include <functional>
#include <optional>
#include <variant>
#include <vector>

namespace gsr {
    class RecordedVideoGrid : public Widget {
    public:
        RecordedVideoGrid(mgl::vec2f size, std::string thumbnailer_program_path);
        RecordedVideoGrid(const RecordedVideoGrid&) = delete;
        RecordedVideoGrid& operator=(const RecordedVideoGrid&) = delete;

        bool on_event(mgl::Event &event, mgl::Window &window, mgl::vec2f offset) override;
        void draw(mgl::Window &window, mgl::vec2f offset) override;

        mgl::vec2f get_size() override;
        mgl::vec2f get_inner_size() override;

        void set_videos(std::vector<RecordedVideo> videos);
        void set_games(std::vector<RecordedGame> games);

        std::function<void(const RecordedVideo &video)> on_select;
        std::function<void(const RecordedVideo &video)> on_delete;
        std::function<void(const RecordedGame &game)> on_select_game;
    private:
        struct ItemTexts {
            mgl::Text name;
            mgl::Text date;
            std::optional<mgl::Text> top_left_label;
            std::optional<mgl::Text> bottom_right_label;
        };

        struct Item {
            std::variant<RecordedVideo, RecordedGame> content;
            std::optional<ItemTexts> texts;

            const RecordedVideo& get_video() const;
        };

        enum class ThumbnailCorner {
            TOP_LEFT,
            BOTTOM_RIGHT
        };

        struct RowRange {
            int first = -1;
            int last = -1;
        };

        struct Layout {
            float spacing = 0.0f;
            float text_padding = 0.0f;
            float item_width = 0.0f;
            float item_height = 0.0f;
            float thumbnail_height = 0.0f;
            int num_rows = 0;
        };

        template <typename Content>
        void set_items(std::vector<Content> contents);

        Layout get_layout() const;
        mgl::vec2f get_item_position(mgl::vec2f grid_pos, int index, const Layout &layout) const;
        int get_item_index_at(mgl::vec2f grid_pos, mgl::vec2f point, const Layout &layout) const;
        int get_hovered_item_index(mgl::Window &window, mgl::vec2f grid_pos, mgl::Scissor scissor, const Layout &layout) const;
        mgl::FloatRect get_delete_button_rect(mgl::vec2f item_pos, const Layout &layout) const;

        void add_row_video_filepaths(int row, const Layout &layout, std::vector<std::string> &video_filepaths) const;
        void update_wanted_thumbnails(RowRange visible_rows, const Layout &layout);

        void create_item_texts_if_needed(Item &item, const Layout &layout);
        void draw_thumbnail(mgl::Window &window, const Item &item, mgl::vec2f item_pos, mgl::vec2f thumbnail_size, bool hovered);
        void draw_thumbnail_label(mgl::Window &window, mgl::Text &text, mgl::vec2f item_pos, const Layout &layout, ThumbnailCorner corner);
        void draw_delete_button(mgl::Window &window, mgl::vec2f item_pos, const Layout &layout, mgl::vec2f mouse_pos);
        void draw_item(mgl::Window &window, Item &item, mgl::vec2f item_pos, const Layout &layout, bool hovered, mgl::vec2f mouse_pos);
    private:
        mgl::vec2f size;
        float text_line_height = 0.0f;
        std::vector<Item> items;
        VideoThumbnails thumbnails;
        RowRange thumbnail_rows;
        std::vector<std::string> wanted_thumbnail_video_filepaths;
    };
}
