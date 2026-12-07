#pragma once

#ifdef _WIN32

#include "GlobalHotkeys.hpp"
#include <windows.h>
#include <unordered_map>
#include <string>
#include <vector>

namespace gsr {
    class GlobalHotkeysWin : public GlobalHotkeys {
    public:
        GlobalHotkeysWin();
        ~GlobalHotkeysWin() override;

        bool bind_key_press(Hotkey hotkey, const std::string &id, GlobalHotkeyCallback callback) override;
        void unbind_key_press(const std::string &id) override;
        void unbind_all_keys() override;
        void poll_events() override;
        void enqueue_hotkey(int hotkey_id);

        HWND get_hwnd() const { return message_hwnd; }

        // Converts an X11/XKB keysym (or Win32 VK) to a Win32 virtual-key code.
        static UINT keysym_to_vk(uint32_t keysym);
        // Converts HotkeyModifier bitmask to Win32 RegisterHotKey MOD_* flags.
        static UINT modifiers_to_win32(uint32_t mod);

    private:
        struct BoundKey {
            int hotkey_id;
            GlobalHotkeyCallback callback;
        };

        HWND message_hwnd = NULL;
        int next_hotkey_id = 1;
        std::unordered_map<std::string, BoundKey> bounds_by_id;
        std::unordered_map<int, std::string> id_by_hotkey_num;
        std::vector<int> pending_hotkeys;
    };
}

#endif // _WIN32
