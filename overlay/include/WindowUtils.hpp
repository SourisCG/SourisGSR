#pragma once

#include <mglpp/system/vec.hpp>
#include <string>
#include <string_view>
#include <vector>

struct wl_display;

namespace gsr {
    struct Monitor {
        mgl::vec2i position; // Logical position on Wayland
        mgl::vec2i size;     // Logical size on Wayland
        std::string name;
    };

    std::string window_title_utf8_sanitize(const char *str, int size);
    /* Returns true if the two monitor names refer to the same drm connector. The display server monitor
       names are not always the same as the drm monitor names (gnome names the HDMI-A-1 connector HDMI-1) */
    bool monitor_names_equal(std::string_view name1, std::string_view name2);
    std::vector<Monitor> get_monitors_wayland(struct wl_display *dpy);
}
