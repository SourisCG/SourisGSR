#pragma once

#ifdef _WIN32

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace gsr {
    enum class CaptureSourceKind {
        MONITOR,
        WINDOW
    };

    // Raw-ish item passed to the pure filtering/formatting code. Tests inject
    // these directly so no real desktop enumeration is needed.
    struct CaptureSourceCandidate {
        CaptureSourceKind kind = CaptureSourceKind::WINDOW;
        std::string device_name; // monitor: "\\\\.\\DISPLAY1"
        uint64_t hwnd = 0;
        std::string title;
        int width = 0;
        int height = 0;
        bool own_process = false;
        bool visible = true;
        bool tool_window = false;
        bool cloaked = false;
        bool zero_size = false;
    };

    struct CaptureSourceItem {
        CaptureSourceKind kind = CaptureSourceKind::WINDOW;
        std::string target;      // "monitor:<device>" / "window:<hwnd>"
        std::string display_title;
    };

    struct CaptureSourceSelection {
        std::string target;
        std::string display_title;
    };

    std::string make_monitor_capture_target(const std::string &device_name);
    std::string make_window_capture_target(uint64_t hwnd);
    bool capture_source_candidate_passes_filter(const CaptureSourceCandidate &candidate);
    std::vector<CaptureSourceItem> capture_sources_from_candidates(const std::vector<CaptureSourceCandidate> &candidates);

    // Enumerates monitors and real top-level windows. Safe to call from the UI
    // thread; may return zero windows in a session without an interactive
    // desktop but still lists monitors when available.
    std::vector<CaptureSourceCandidate> enumerate_capture_source_candidates();
    std::vector<CaptureSourceItem> enumerate_capture_sources();

    // Overlay-owned Win32 picker. The window is topmost and owned by the
    // overlay so it appears above games/fullscreen windows.
    class CaptureSourcePicker {
    public:
        CaptureSourcePicker();
        CaptureSourcePicker(const CaptureSourcePicker &) = delete;
        CaptureSourcePicker &operator=(const CaptureSourcePicker &) = delete;
        ~CaptureSourcePicker();

        bool create(HWND owner, std::vector<CaptureSourceItem> items = {}, bool enumerate_if_empty = true);
        void set_items(std::vector<CaptureSourceItem> items);
        void refresh();
        void show();
        void cancel();
        void select_current();
        // Pumps pending window messages. Returns false once the dialog has
        // been destroyed.
        bool pump_once();
        // Blocking modal loop. Returns the selection, or nullopt on cancel.
        std::optional<CaptureSourceSelection> run();

        bool is_open() const;
        HWND get_hwnd() const { return hwnd_; }
        const std::vector<CaptureSourceItem> &get_items() const { return items_; }
        const std::optional<CaptureSourceSelection> &get_selection() const { return selection_; }

    private:
        static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
        void populate_list();
        void layout_children();
        void ensure_class_registered();
        void on_accept();

        HWND hwnd_ = nullptr;
        HWND owner_ = nullptr;
        HWND listbox_ = nullptr;
        HWND refresh_button_ = nullptr;
        HWND select_button_ = nullptr;
        HWND cancel_button_ = nullptr;
        std::vector<CaptureSourceItem> items_;
        std::optional<CaptureSourceSelection> selection_;
        bool class_registered_ = false;
    };

    // Shows the picker modally. Returns nullopt when canceled or when the
    // dialog could not be created.
    std::optional<CaptureSourceSelection> show_capture_source_picker(HWND owner);
}

#endif // _WIN32
