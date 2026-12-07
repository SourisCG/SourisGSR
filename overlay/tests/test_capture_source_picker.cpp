#ifdef _WIN32

#include "../include/CaptureSourcePicker.hpp"

#include <cstdio>
#include <string>
#include <vector>

#define CHECK(expr) do { \
    if(!(expr)) { \
        std::fprintf(stderr, "FAILED: %s (%s:%d)\n", #expr, __FILE__, __LINE__); \
        return 1; \
    } \
} while(0)

using namespace gsr;

static CaptureSourceCandidate make_window_candidate(uint64_t hwnd, const char *title, int width, int height) {
    CaptureSourceCandidate candidate;
    candidate.kind = CaptureSourceKind::WINDOW;
    candidate.hwnd = hwnd;
    candidate.title = title;
    candidate.width = width;
    candidate.height = height;
    return candidate;
}

int main() {
    std::printf("=== CAPTURE SOURCE PICKER TESTS ===\n");

    // Target formatting is the contract consumed by sgsr (-w argument).
    CHECK(make_monitor_capture_target("\\\\.\\DISPLAY1") == "monitor:\\\\.\\DISPLAY1");
    CHECK(make_window_capture_target(0x1234) == "window:4660");
    CHECK(make_window_capture_target(1) == "window:1");

    // Pure filtering with injected fake items (no desktop enumeration).
    std::vector<CaptureSourceCandidate> candidates;
    CaptureSourceCandidate monitor;
    monitor.kind = CaptureSourceKind::MONITOR;
    monitor.device_name = "\\\\.\\DISPLAY2";
    monitor.title = "Pantalla 2: 2560x1440";
    monitor.width = 2560;
    monitor.height = 1440;
    candidates.push_back(monitor);

    CaptureSourceCandidate own = make_window_candidate(10, "SourisGSR overlay", 1280, 720);
    own.own_process = true;
    candidates.push_back(own);

    CaptureSourceCandidate hidden = make_window_candidate(11, "Hidden", 800, 600);
    hidden.visible = false;
    candidates.push_back(hidden);

    CaptureSourceCandidate tool = make_window_candidate(12, "Tool window", 320, 200);
    tool.tool_window = true;
    candidates.push_back(tool);

    CaptureSourceCandidate cloaked = make_window_candidate(13, "Cloaked UWP", 800, 600);
    cloaked.cloaked = true;
    candidates.push_back(cloaked);

    CaptureSourceCandidate empty_title = make_window_candidate(14, "", 800, 600);
    candidates.push_back(empty_title);

    CaptureSourceCandidate zero = make_window_candidate(15, "Zero size", 0, 0);
    zero.zero_size = true;
    candidates.push_back(zero);

    CaptureSourceCandidate valid = make_window_candidate(0xAB, "Game\nWindow", 1920, 1080);
    candidates.push_back(valid);

    const std::vector<CaptureSourceItem> items = capture_sources_from_candidates(candidates);
    CHECK(items.size() == 2);
    CHECK(items[0].kind == CaptureSourceKind::MONITOR);
    CHECK(items[0].target == "monitor:\\\\.\\DISPLAY2");
    CHECK(items[0].display_title == "Pantalla 2: 2560x1440");
    CHECK(items[1].kind == CaptureSourceKind::WINDOW);
    CHECK(items[1].target == "window:171");
    CHECK(items[1].display_title == "GameWindow");

    // A real enumeration must never crash, even in a headless session.
    const std::vector<CaptureSourceItem> real_items = enumerate_capture_sources();
    std::printf("Real enumeration returned %zu source(s)\n", real_items.size());
    for(const CaptureSourceItem &item : real_items) {
        CHECK(!item.target.empty());
        CHECK(item.target.rfind("monitor:", 0) == 0 || item.target.rfind("window:", 0) == 0);
    }

    // Dialog lifecycle: create, populated list, cancel via PostMessage, pump
    // until destroyed. This must not hang.
    std::vector<CaptureSourceItem> fake_items = {
        CaptureSourceItem{CaptureSourceKind::MONITOR, "monitor:\\\\.\\DISPLAY1", "Pantalla 1: 1920x1080"},
        CaptureSourceItem{CaptureSourceKind::WINDOW, "window:123", "Game (1920x1080)"},
    };

    {
        CaptureSourcePicker picker;
        CHECK(picker.create(nullptr, fake_items, false));
        CHECK(picker.get_hwnd() != nullptr);
        CHECK(picker.get_items().size() == 2);
        picker.show();
        CHECK(picker.is_open());
        picker.cancel();

        bool closed = false;
        for(int i = 0; i < 200; ++i) {
            if(!picker.pump_once()) {
                closed = true;
                break;
            }
            Sleep(5);
        }
        CHECK(closed);
        CHECK(!picker.is_open());
        CHECK(!picker.get_selection().has_value());
    }

    // Selecting via Select/double-click path.
    {
        CaptureSourcePicker picker;
        CHECK(picker.create(nullptr, fake_items, false));
        picker.show();
        picker.select_current();
        CHECK(!picker.is_open());
        CHECK(picker.get_selection().has_value());
        CHECK(picker.get_selection()->target == "monitor:\\\\.\\DISPLAY1");
        CHECK(picker.get_selection()->display_title == "Pantalla 1: 1920x1080");
    }

    // An empty list is valid (headless); accepting does nothing and cancel works.
    {
        CaptureSourcePicker picker;
        CHECK(picker.create(nullptr, {}, false));
        CHECK(picker.get_items().empty());
        picker.select_current();
        CHECK(picker.is_open());
        picker.cancel();
        for(int i = 0; i < 200 && picker.is_open(); ++i) {
            picker.pump_once();
            Sleep(5);
        }
        CHECK(!picker.is_open());
    }

    std::printf("=== ALL CAPTURE SOURCE PICKER TESTS PASSED ===\n");
    return 0;
}

#else
int main() { return 0; }
#endif
