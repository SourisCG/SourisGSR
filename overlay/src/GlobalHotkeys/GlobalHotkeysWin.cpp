#ifdef _WIN32

#include "../../include/GlobalHotkeys/GlobalHotkeysWin.hpp"
#include <cstdio>
#include <cstring>
#include <utility>

namespace gsr {

static const wchar_t *HOTKEY_WINDOW_CLASS_NAME = L"SourisGSROverlayHotkeyWindow";

static LRESULT CALLBACK HotkeyWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW *create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (msg == WM_HOTKEY) {
        GlobalHotkeysWin *self = reinterpret_cast<GlobalHotkeysWin*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self)
            self->enqueue_hotkey(static_cast<int>(wParam));
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

GlobalHotkeysWin::GlobalHotkeysWin() {
    HINSTANCE hInstance = GetModuleHandleW(NULL);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.lpfnWndProc = HotkeyWndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = HOTKEY_WINDOW_CLASS_NAME;
    RegisterClassExW(&wc);

    // Message-only window (HWND_MESSAGE) for RegisterHotKey delivery without creating a visible window.
    message_hwnd = CreateWindowExW(
        0,
        HOTKEY_WINDOW_CLASS_NAME,
        L"SourisGSR_Hotkeys",
        0,
        0, 0, 0, 0,
        HWND_MESSAGE,
        NULL,
        hInstance,
        this
    );
    if (!message_hwnd) {
        // Fallback to hidden popup if HWND_MESSAGE is unavailable in a restricted session.
        message_hwnd = CreateWindowExW(
            0,
            HOTKEY_WINDOW_CLASS_NAME,
            L"SourisGSR_Hotkeys",
            WS_POPUP,
            0, 0, 0, 0,
            NULL,
            NULL,
            hInstance,
            this
        );
    }
}

GlobalHotkeysWin::~GlobalHotkeysWin() {
    unbind_all_keys();
    if (message_hwnd) {
        DestroyWindow(message_hwnd);
        message_hwnd = NULL;
    }
    UnregisterClassW(HOTKEY_WINDOW_CLASS_NAME, GetModuleHandleW(NULL));
}

UINT GlobalHotkeysWin::modifiers_to_win32(uint32_t mod) {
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

UINT GlobalHotkeysWin::keysym_to_vk(uint32_t keysym) {
    // ASCII letters: X11 lowercase keysyms ('a'..'z') -> Win32 VK ('A'..'Z')
    if (keysym >= 'a' && keysym <= 'z')
        return static_cast<UINT>('A' + (keysym - 'a'));
    if (keysym >= 'A' && keysym <= 'Z')
        return static_cast<UINT>(keysym);
    if (keysym >= '0' && keysym <= '9')
        return static_cast<UINT>(keysym);

    // X11 Function keys (XK_F1 = 0xffbe .. XK_F24 = 0xffd5)
    if (keysym >= 0xffbe && keysym <= 0xffd5)
        return static_cast<UINT>(VK_F1 + (keysym - 0xffbe));

    // X11 Numpad digits (XK_KP_0 = 0xffb0 .. XK_KP_9 = 0xffb9)
    if (keysym >= 0xffb0 && keysym <= 0xffb9)
        return static_cast<UINT>(VK_NUMPAD0 + (keysym - 0xffb0));

    switch (keysym) {
        // Common ASCII / OEM punctuation
        case 0x0020: return VK_SPACE;      // XK_space
        case 0x002d: return VK_OEM_MINUS;  // XK_minus '-'
        case 0x003d: return VK_OEM_PLUS;   // XK_equal '='
        case 0x005b: return VK_OEM_4;      // XK_bracketleft '['
        case 0x005d: return VK_OEM_6;      // XK_bracketright ']'
        case 0x005c: return VK_OEM_5;      // XK_backslash '\\'
        case 0x003b: return VK_OEM_1;      // XK_semicolon ';'
        case 0x0027: return VK_OEM_7;      // XK_apostrophe '\''
        case 0x002c: return VK_OEM_COMMA;  // XK_comma ','
        case 0x002e: return VK_OEM_PERIOD; // XK_period '.'
        case 0x002f: return VK_OEM_2;      // XK_slash '/'
        case 0x0060: return VK_OEM_3;      // XK_grave '`'

        // Control / navigation keys (X11 keysyms)
        case 0xff08: return VK_BACK;       // XK_BackSpace
        case 0xff09: return VK_TAB;        // XK_Tab
        case 0xff0d: return VK_RETURN;     // XK_Return
        case 0xff13: return VK_PAUSE;      // XK_Pause
        case 0xff14: return VK_SCROLL;     // XK_Scroll_Lock
        case 0xff1b: return VK_ESCAPE;     // XK_Escape
        case 0xffff: return VK_DELETE;     // XK_Delete

        case 0xff50: return VK_HOME;       // XK_Home
        case 0xff51: return VK_LEFT;       // XK_Left
        case 0xff52: return VK_UP;         // XK_Up
        case 0xff53: return VK_RIGHT;      // XK_Right
        case 0xff54: return VK_DOWN;       // XK_Down
        case 0xff55: return VK_PRIOR;      // XK_Prior / Page_Up
        case 0xff56: return VK_NEXT;       // XK_Next / Page_Down
        case 0xff57: return VK_END;        // XK_End

        case 0xff61: return VK_SNAPSHOT;   // XK_Print
        case 0xff63: return VK_INSERT;     // XK_Insert
        case 0xff67: return VK_APPS;       // XK_Menu
        case 0xff7f: return VK_NUMLOCK;    // XK_Num_Lock
        case 0xffe5: return VK_CAPITAL;    // XK_Caps_Lock

        // Numpad control & operators
        case 0xff8d: return VK_RETURN;     // XK_KP_Enter
        case 0xff95: return VK_HOME;       // XK_KP_Home
        case 0xff96: return VK_LEFT;       // XK_KP_Left
        case 0xff97: return VK_UP;         // XK_KP_Up
        case 0xff98: return VK_RIGHT;      // XK_KP_Right
        case 0xff99: return VK_DOWN;       // XK_KP_Down
        case 0xff9a: return VK_PRIOR;      // XK_KP_Prior
        case 0xff9b: return VK_NEXT;       // XK_KP_Next
        case 0xff9c: return VK_END;        // XK_KP_End
        case 0xff9e: return VK_INSERT;     // XK_KP_Insert
        case 0xff9f: return VK_DELETE;     // XK_KP_Delete
        case 0xffaa: return VK_MULTIPLY;   // XK_KP_Multiply
        case 0xffab: return VK_ADD;        // XK_KP_Add
        case 0xffac: return VK_SEPARATOR;  // XK_KP_Separator
        case 0xffad: return VK_SUBTRACT;   // XK_KP_Subtract
        case 0xffae: return VK_DECIMAL;    // XK_KP_Decimal
        case 0xffaf: return VK_DIVIDE;     // XK_KP_Divide

        // Media keys (XF86 keysyms)
        case 0x1008ff11: return VK_VOLUME_DOWN;
        case 0x1008ff12: return VK_VOLUME_MUTE;
        case 0x1008ff13: return VK_VOLUME_UP;
        case 0x1008ff14: return VK_MEDIA_PLAY_PAUSE;
        case 0x1008ff15: return VK_MEDIA_STOP;
        case 0x1008ff16: return VK_MEDIA_PREV_TRACK;
        case 0x1008ff17: return VK_MEDIA_NEXT_TRACK;

        default:
            // Pass through native Win32 VK codes (e.g. VK_F1..VK_F24, VK_NUMPAD0..9, etc.)
            return static_cast<UINT>(keysym);
    }
}

bool GlobalHotkeysWin::bind_key_press(Hotkey hotkey, const std::string &id, GlobalHotkeyCallback callback) {
    unbind_key_press(id);
    if (!message_hwnd || hotkey.key == 0)
        return false;

    const UINT fsModifiers = modifiers_to_win32(hotkey.modifiers) | MOD_NOREPEAT;
    const UINT vk = keysym_to_vk(hotkey.key);
    if (vk == 0)
        return false;

    const int current_id = next_hotkey_id++;
    if (!RegisterHotKey(message_hwnd, current_id, fsModifiers, vk)) {
        fprintf(stderr, "Warning: failed to register global hotkey '%s' (error %lu)\n", id.c_str(), (unsigned long)GetLastError());
        return false;
    }

    bounds_by_id[id] = BoundKey{current_id, std::move(callback)};
    id_by_hotkey_num[current_id] = id;
    return true;
}

void GlobalHotkeysWin::unbind_key_press(const std::string &id) {
    auto it = bounds_by_id.find(id);
    if (it != bounds_by_id.end()) {
        if (message_hwnd)
            UnregisterHotKey(message_hwnd, it->second.hotkey_id);
        id_by_hotkey_num.erase(it->second.hotkey_id);
        bounds_by_id.erase(it);
    }
}

void GlobalHotkeysWin::unbind_all_keys() {
    for (auto &pair : bounds_by_id) {
        if (message_hwnd)
            UnregisterHotKey(message_hwnd, pair.second.hotkey_id);
    }
    bounds_by_id.clear();
    id_by_hotkey_num.clear();
}

void GlobalHotkeysWin::poll_events() {
    if (!message_hwnd)
        return;

    auto invoke_hotkey = [this](int hotkey_num) {
        auto it = id_by_hotkey_num.find(hotkey_num);
        if (it == id_by_hotkey_num.end())
            return;

        auto bound_it = bounds_by_id.find(it->second);
        if (bound_it != bounds_by_id.end() && bound_it->second.callback) {
            bound_it->second.callback(it->second);
        }
    };

    MSG msg;
    while (PeekMessageW(&msg, message_hwnd, WM_HOTKEY, WM_HOTKEY, PM_REMOVE)) {
        invoke_hotkey(static_cast<int>(msg.wParam));
    }

    // WM_HOTKEY retrieved via PeekMessage above is never dispatched to
    // HotkeyWndProc, so pending_hotkeys stays empty in the normal path. If a
    // message was ever dispatched, HotkeyWndProc queues it here instead.
    std::vector<int> pending;
    pending.swap(pending_hotkeys);
    for (int hotkey_num : pending)
        invoke_hotkey(hotkey_num);
}

void GlobalHotkeysWin::enqueue_hotkey(int hotkey_id) {
    pending_hotkeys.push_back(hotkey_id);
}

} // namespace gsr

#endif // _WIN32
