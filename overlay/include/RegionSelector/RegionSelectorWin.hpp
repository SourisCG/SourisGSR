#pragma once

#ifdef _WIN32

#include "RegionSelector.hpp"
#include "../Win32Compat.hpp"
#include <mglpp/graphics/Color.hpp>

namespace gsr {
    class RegionSelectorWin : public RegionSelector {
    public:
        RegionSelectorWin();
        RegionSelectorWin(const RegionSelectorWin&) = delete;
        RegionSelectorWin& operator=(const RegionSelectorWin&) = delete;
        ~RegionSelectorWin() override;

        bool start(SelectionType selection_type, mgl::Color border_color) override;
        void stop() override;
        void cancel() override;
        bool is_started() const override;
        bool failed() const override;
        void handle_event(void *native_event) override;
        bool take_selection() override;
        bool take_canceled() override;
        Region get_region_selection(struct wl_display *wayland_dpy) const override;
        SelectionType get_selection_type() const override;
        std::string get_selected_window_target() const override { return selected_window_target; }

    private:
        static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

        void destroy_window();
        void begin_drag(int x, int y);
        void update_drag(int x, int y);
        void finish_drag(int x, int y);
        void pick_window_at(int x, int y);
        void paint(HDC dc);

        HWND hwnd = NULL;
        bool class_registered = false;
        bool started = false;
        bool selected = false;
        bool canceled = false;
        SelectionType selection_type = SelectionType::NONE;
        mgl::Color border_color = mgl::Color(255, 255, 255, 255);

        POINT virtual_origin{0, 0};
        POINT drag_start{0, 0};
        POINT drag_current{0, 0};
        bool dragging = false;
        Region region{};
        std::string selected_window_target;
    };
}

#endif
