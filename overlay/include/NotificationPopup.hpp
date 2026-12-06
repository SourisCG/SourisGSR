#pragma once

#include <mglpp/graphics/Color.hpp>
#include <chrono>
#include <memory>
#include <string>

struct wl_display;

namespace gsr {
    struct NotificationPopupOptions {
        std::string title;
        std::string message;
        std::string icon_path;
        mgl::Color icon_color = mgl::Color(255, 255, 255, 255);
        mgl::Color accent_color = mgl::Color(0, 210, 106, 255);
        std::string monitor_name;
        double timeout_seconds = 5.0;
        bool rounded_corners = true;
        bool tint_icon = true;
    };

    // Native Wayland wlr-layer-shell corner toast notification (ShadowPlay-style).
    // Renders into a tightly-sized, non-focus-stealing, click-through overlay surface
    // and auto-fades out after the configured timeout.
    class NotificationPopup {
    public:
        explicit NotificationPopup(struct wl_display *wayland_dpy);
        NotificationPopup(const NotificationPopup&) = delete;
        NotificationPopup& operator=(const NotificationPopup&) = delete;
        ~NotificationPopup();

        bool show(const NotificationPopupOptions &options);
        void hide();
        void update();
        bool is_visible() const;

        struct Impl;
    private:
        std::unique_ptr<Impl> impl;
    };
}
