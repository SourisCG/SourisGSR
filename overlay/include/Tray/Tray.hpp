#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>
#include <stdint.h>

namespace gsr {
    class TraySni;

    enum class TrayState {
        IDLE,
        RECORDING,
        PAUSED
    };

    enum class TrayAction {
        TOGGLE_SHOW,
        TOGGLE_RECORD,
        TOGGLE_REPLAY,
        SAVE_REPLAY,
        QUIT
    };

    struct TrayMenuItem {
        int32_t id;
        const char *label;
        TrayAction action;
        bool is_separator = false;
    };

    inline constexpr TrayMenuItem tray_menu_items[] = {
        { 1,  "Mostrar",        TrayAction::TOGGLE_SHOW,   false },
        { 2,  "Grabar",         TrayAction::TOGGLE_RECORD, false },
        { 3,  "Replay",         TrayAction::TOGGLE_REPLAY, false },
        { 4,  "Guardar replay", TrayAction::SAVE_REPLAY,   false },
        { 10, "",               TrayAction::TOGGLE_SHOW,   true  },
        { 5,  "Salir",          TrayAction::QUIT,          false },
    };

    struct TrayPixmap {
        int32_t width = 0;
        int32_t height = 0;
        std::vector<unsigned char> argb_data;
    };

    class Tray {
    public:
        Tray();
        Tray(const Tray&) = delete;
        Tray& operator=(const Tray&) = delete;
        ~Tray();

        void init(const std::string &resources_path, bool enabled);
        void poll();
        void set_icon(TrayState icon);
        void set_enabled(bool enabled);

        std::function<void()> on_toggle_show;
        std::function<void()> on_toggle_record;
        std::function<void()> on_toggle_replay;
        std::function<void()> on_save_replay;
        std::function<void()> on_quit;
    private:
        void run_action(TrayAction action);
        const TrayPixmap* get_current_pixmap() const;
    private:
        std::unique_ptr<TraySni> sni;
        bool enabled = false;
        TrayPixmap pixmaps[3];
        TrayState icon = TrayState::IDLE;
    };
}
