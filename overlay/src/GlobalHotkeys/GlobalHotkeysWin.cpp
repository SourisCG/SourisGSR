#ifdef _WIN32

#include "../../include/GlobalHotkeys/GlobalHotkeysWin.hpp"
#include <stdio.h>

namespace gsr {

static const char* WINDOW_CLASS_NAME = "SourisGSROverlayHotkeyWindow";

static LRESULT CALLBACK HotkeyWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_HOTKEY) {
        // Handled via PeekMessage in poll_events
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

GlobalHotkeysWin::GlobalHotkeysWin() {
    WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = HotkeyWndProc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = WINDOW_CLASS_NAME;
    RegisterClassA(&wc);

    message_hwnd = CreateWindowA(WINDOW_CLASS_NAME, "SourisGSR_Hotkeys", WS_POPUP, 0, 0, 0, 0, NULL, NULL, wc.hInstance, NULL);
}

GlobalHotkeysWin::~GlobalHotkeysWin() {
    unbind_all_keys();
    if (message_hwnd) {
        DestroyWindow(message_hwnd);
        message_hwnd = NULL;
    }
    UnregisterClassA(WINDOW_CLASS_NAME, GetModuleHandleA(NULL));
}

static UINT hotkey_modifiers_to_win32(uint32_t mod) {
    UINT fsModifiers = 0;
    if (mod & (HOTKEY_MOD_LALT | HOTKEY_MOD_RALT))
        fsModifiers |= MOD_ALT;
    if (mod & (HOTKEY_MOD_LCTRL | HOTKEY_MOD_RCTRL))
        fsModifiers |= MOD_CONTROL;
    if (mod & (HOTKEY_MOD_LSHIFT | HOTKEY_MOD_RSHIFT))
        fsModifiers |= MOD_SHIFT;
    if (mod & (HOTKEY_MOD_LSUPER | HOTKEY_MOD_RSUPER))
        fsModifiers |= MOD_WIN;
    return fsModifiers;
}

bool GlobalHotkeysWin::bind_key_press(Hotkey hotkey, const std::string &id, GlobalHotkeyCallback callback) {
    unbind_key_press(id);

    UINT fsModifiers = hotkey_modifiers_to_win32(hotkey.modifiers) | MOD_NOREPEAT;
    UINT vk = hotkey.key;

    // Standard translation for common keys (X11 keysym 'z' or 'Z' -> 'Z')
    if (vk >= 'a' && vk <= 'z') {
        vk = 'A' + (vk - 'a');
    }

    int current_id = next_hotkey_id++;
    if (!RegisterHotKey(message_hwnd, current_id, fsModifiers, vk)) {
        return false;
    }

    bounds_by_id[id] = BoundKey{current_id, callback};
    id_by_hotkey_num[current_id] = id;
    return true;
}

void GlobalHotkeysWin::unbind_key_press(const std::string &id) {
    auto it = bounds_by_id.find(id);
    if (it != bounds_by_id.end()) {
        UnregisterHotKey(message_hwnd, it->second.hotkey_id);
        id_by_hotkey_num.erase(it->second.hotkey_id);
        bounds_by_id.erase(it);
    }
}

void GlobalHotkeysWin::unbind_all_keys() {
    for (auto &pair : bounds_by_id) {
        UnregisterHotKey(message_hwnd, pair.second.hotkey_id);
    }
    bounds_by_id.clear();
    id_by_hotkey_num.clear();
}

void GlobalHotkeysWin::poll_events() {
    MSG msg;
    while (PeekMessageA(&msg, message_hwnd, WM_HOTKEY, WM_HOTKEY, PM_REMOVE)) {
        int hotkey_num = (int)msg.wParam;
        auto it = id_by_hotkey_num.find(hotkey_num);
        if (it != id_by_hotkey_num.end()) {
            auto bound_it = bounds_by_id.find(it->second);
            if (bound_it != bounds_by_id.end() && bound_it->second.callback) {
                bound_it->second.callback(it->second);
            }
        }
    }
}

} // namespace gsr

#endif // _WIN32
