#ifdef _WIN32

#include "../../include/Tray/Tray.hpp"
#include "../../include/Translation.hpp"
#include "../../include/Utils.hpp"
#include "../../include/Win32Compat.hpp"

#include <algorithm>
using std::min;
using std::max;
#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace gsr {
    // The Windows tray doesn't use the D-Bus StatusNotifierItem backend, but
    // Tray owns a unique_ptr<TraySni>. Provide a complete local type so the
    // unique_ptr destructor can be instantiated in this translation unit.
    class TraySni {};

    namespace {
        constexpr UINT WM_TRAYICON = WM_APP + 200;
        constexpr UINT TRAY_ICON_ID = 1;
        constexpr const wchar_t *TRAY_WINDOW_CLASS = L"SourisGSR_TrayWindowClass";

        constexpr UINT IDM_TRAY_SHOW = 1001;
        constexpr UINT IDM_TRAY_RECORD = 1002;
        constexpr UINT IDM_TRAY_REPLAY = 1003;
        constexpr UINT IDM_TRAY_SAVE_REPLAY = 1004;
        constexpr UINT IDM_TRAY_QUIT = 1005;

        std::wstring utf8_to_wide(const std::string &str) {
            if(str.empty())
                return std::wstring();
            const int size = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), (int)str.size(), nullptr, 0);
            if(size <= 0)
                return std::wstring();
            std::wstring result((size_t)size, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, str.c_str(), (int)str.size(), result.data(), size);
            return result;
        }

        struct TrayWinData {
            HWND hwnd = NULL;
            std::thread worker;
            std::atomic<bool> running{false};
            std::atomic<bool> settled{false};
            std::atomic<bool> enabled{false};
            std::atomic<int> state{0};
            std::string resources_path;
            std::mutex mutex;
            std::queue<std::string> commands;
            HICON icons[3]{};
            bool gdiplus_started = false;
            ULONG_PTR gdiplus_token = 0;
            bool class_registered = false;

            ~TrayWinData() {
                for(HICON &icon : icons) {
                    if(icon) {
                        DestroyIcon(icon);
                        icon = nullptr;
                    }
                }
                if(gdiplus_started)
                    Gdiplus::GdiplusShutdown(gdiplus_token);
            }
        };

        std::mutex tray_data_mutex;
        std::unordered_map<Tray*, std::unique_ptr<TrayWinData>> tray_data;

        TrayWinData *get_data(Tray *tray) {
            std::lock_guard<std::mutex> lock(tray_data_mutex);
            auto it = tray_data.find(tray);
            if(it == tray_data.end())
                return nullptr;
            return it->second.get();
        }

        void enqueue(Tray *tray, const char *command) {
            TrayWinData *data = get_data(tray);
            if(!data || !command)
                return;
            {
                std::lock_guard<std::mutex> lock(data->mutex);
                data->commands.emplace(command);
            }
        }

        HICON load_png_icon(TrayWinData *data, const char *filename) {
            std::string path = data->resources_path;
            if(!path.empty() && path.back() != '/' && path.back() != '\\')
                path += "/";
            path += "images/";
            path += filename;

            const std::wstring wide_path = utf8_to_wide(path);
            Gdiplus::Bitmap bitmap(wide_path.c_str());
            if(bitmap.GetLastStatus() == Gdiplus::Ok) {
                HICON icon = NULL;
                if(bitmap.GetHICON(&icon) == Gdiplus::Ok && icon)
                    return icon;
            }

            HICON fallback = (HICON)LoadImageW(NULL, wide_path.c_str(), IMAGE_ICON, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE);
            if(fallback)
                return fallback;
            return CopyIcon(LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION));
        }

        void update_tray_icon(TrayWinData *data) {
            if(!data->hwnd)
                return;

            const int state = data->state.load();
            HICON icon = data->icons[state >= 0 && state < 3 ? state : 0];
            NOTIFYICONDATAW nid{};
            nid.cbSize = sizeof(nid);
            nid.hWnd = data->hwnd;
            nid.uID = TRAY_ICON_ID;
            nid.uFlags = NIF_ICON;
            nid.hIcon = icon ? icon : (HICON)LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
            Shell_NotifyIconW(NIM_MODIFY, &nid);
        }

        void add_tray_icon(TrayWinData *data) {
            if(!data->hwnd)
                return;

            NOTIFYICONDATAW nid{};
            nid.cbSize = sizeof(nid);
            nid.hWnd = data->hwnd;
            nid.uID = TRAY_ICON_ID;
            nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
            nid.uCallbackMessage = WM_TRAYICON;
            nid.hIcon = data->icons[data->state.load()] ? data->icons[data->state.load()] : (HICON)LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
            wcsncpy_s(nid.szTip, L"SourisGSR", _TRUNCATE);
            nid.uVersion = NOTIFYICON_VERSION_4;
            if(Shell_NotifyIconW(NIM_ADD, &nid))
                Shell_NotifyIconW(NIM_SETVERSION, &nid);
        }

        void remove_tray_icon(TrayWinData *data) {
            if(!data->hwnd)
                return;
            NOTIFYICONDATAW nid{};
            nid.cbSize = sizeof(nid);
            nid.hWnd = data->hwnd;
            nid.uID = TRAY_ICON_ID;
            Shell_NotifyIconW(NIM_DELETE, &nid);
        }

        LRESULT CALLBACK TrayWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
            if(msg == WM_NCCREATE) {
                CREATESTRUCTW *create_struct = (CREATESTRUCTW*)lparam;
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)create_struct->lpCreateParams);
                return TRUE;
            }

            Tray *tray = (Tray*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
            if(!tray)
                return DefWindowProcW(hwnd, msg, wparam, lparam);

            if(msg == WM_TRAYICON) {
                const UINT event_id = LOWORD(lparam);
                if(event_id == WM_LBUTTONUP || event_id == NIN_SELECT) {
                    enqueue(tray, "toggle-show");
                    return 0;
                }
                if(event_id == WM_RBUTTONUP || event_id == WM_CONTEXTMENU) {
                    POINT cursor_position{};
                    GetCursorPos(&cursor_position);
                    SetForegroundWindow(hwnd);

                    HMENU menu = CreatePopupMenu();
                    if(menu) {
                        AppendMenuW(menu, MF_STRING, IDM_TRAY_SHOW, utf8_to_wide(TR("Show UI")).c_str());
                        AppendMenuW(menu, MF_STRING, IDM_TRAY_RECORD, utf8_to_wide(TR("Record")).c_str());
                        AppendMenuW(menu, MF_STRING, IDM_TRAY_REPLAY, utf8_to_wide(TR("Replay")).c_str());
                        AppendMenuW(menu, MF_STRING, IDM_TRAY_SAVE_REPLAY, utf8_to_wide(TR("Save replay")).c_str());
                        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
                        AppendMenuW(menu, MF_STRING, IDM_TRAY_QUIT, utf8_to_wide(TR("Quit")).c_str());

                        const UINT command = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, cursor_position.x, cursor_position.y, hwnd, NULL);
                        DestroyMenu(menu);
                        PostMessageW(hwnd, WM_NULL, 0, 0);

                        if(command == IDM_TRAY_SHOW)
                            enqueue(tray, "toggle-show");
                        else if(command == IDM_TRAY_RECORD)
                            enqueue(tray, "toggle-record");
                        else if(command == IDM_TRAY_REPLAY)
                            enqueue(tray, "toggle-replay");
                        else if(command == IDM_TRAY_SAVE_REPLAY)
                            enqueue(tray, "replay-save");
                        else if(command == IDM_TRAY_QUIT)
                            enqueue(tray, "quit");
                    }
                    return 0;
                }
                return 0;
            }

            if(msg == WM_APP + 201 || msg == WM_APP + 202 || msg == WM_APP + 203) {
                TrayWinData *data = get_data(tray);
                if(data) {
                    if(msg == WM_APP + 201)
                        update_tray_icon(data);
                    else if(msg == WM_APP + 202)
                        remove_tray_icon(data);
                    else if(data->enabled.load())
                        add_tray_icon(data);
                }
                return 0;
            }

            if(msg == WM_CLOSE) {
                PostQuitMessage(0);
                return 0;
            }

            return DefWindowProcW(hwnd, msg, wparam, lparam);
        }

        void tray_thread_main(Tray *tray, TrayWinData *data) {
            const HINSTANCE instance = GetModuleHandleW(NULL);

            if(!data->gdiplus_started) {
                Gdiplus::GdiplusStartupInput input;
                data->gdiplus_started = Gdiplus::GdiplusStartup(&data->gdiplus_token, &input, nullptr) == Gdiplus::Ok;
            }

            if(!data->class_registered) {
                WNDCLASSEXW window_class{};
                window_class.cbSize = sizeof(window_class);
                window_class.lpfnWndProc = TrayWndProc;
                window_class.hInstance = instance;
                window_class.lpszClassName = TRAY_WINDOW_CLASS;
                if(RegisterClassExW(&window_class) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS)
                    data->class_registered = true;
            }

            data->icons[0] = load_png_icon(data, "tray_idle.png");
            data->icons[1] = load_png_icon(data, "tray_recording.png");
            data->icons[2] = load_png_icon(data, "tray_paused.png");

            data->hwnd = CreateWindowExW(0, TRAY_WINDOW_CLASS, L"SourisGSR_Tray", WS_POPUP, 0, 0, 0, 0, NULL, NULL, instance, tray);
            if(!data->hwnd) {
                data->running.store(false);
                data->settled.store(true);
                return;
            }

            if(data->enabled.load())
                add_tray_icon(data);
            data->settled.store(true);

            MSG msg;
            while(data->running.load() && GetMessageW(&msg, NULL, 0, 0) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }

            remove_tray_icon(data);
            if(data->hwnd) {
                DestroyWindow(data->hwnd);
                data->hwnd = NULL;
            }
            if(data->class_registered) {
                UnregisterClassW(TRAY_WINDOW_CLASS, instance);
                data->class_registered = false;
            }
            data->running.store(false);
        }
    }

    Tray::Tray() {
        std::lock_guard<std::mutex> lock(tray_data_mutex);
        tray_data[this] = std::make_unique<TrayWinData>();
    }

    Tray::~Tray() {
        TrayWinData *data = get_data(this);
        if(data) {
            data->running.store(false);
            if(data->hwnd)
                PostMessageW(data->hwnd, WM_CLOSE, 0, 0);
            if(data->worker.joinable())
                data->worker.join();
        }
        std::lock_guard<std::mutex> lock(tray_data_mutex);
        tray_data.erase(this);
    }

    void Tray::init(const std::string &resources_path, bool enabled) {
        TrayWinData *data = get_data(this);
        if(!data)
            return;

        {
            std::lock_guard<std::mutex> lock(data->mutex);
            data->resources_path = resources_path;
        }
        data->enabled.store(enabled);
        if(enabled && !data->running.exchange(true)) {
            data->settled.store(false);
            data->worker = std::thread(tray_thread_main, this, data);
            for(int i = 0; i < 50 && !data->settled.load(); ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }

    void Tray::poll() {
        TrayWinData *data = get_data(this);
        if(!data)
            return;

        std::queue<std::string> commands;
        {
            std::lock_guard<std::mutex> lock(data->mutex);
            std::swap(commands, data->commands);
        }

        while(!commands.empty()) {
            const std::string command = std::move(commands.front());
            commands.pop();
            if(command == "toggle-show" && on_toggle_show)
                on_toggle_show();
            else if(command == "toggle-record" && on_toggle_record)
                on_toggle_record();
            else if(command == "toggle-replay" && on_toggle_replay)
                on_toggle_replay();
            else if(command == "replay-save" && on_save_replay)
                on_save_replay();
            else if(command == "quit" && on_quit)
                on_quit();
        }
    }

    void Tray::set_icon(TrayState icon) {
        TrayWinData *data = get_data(this);
        if(!data)
            return;

        int state = 0;
        switch(icon) {
            case TrayState::IDLE: state = 0; break;
            case TrayState::RECORDING: state = 1; break;
            case TrayState::PAUSED: state = 2; break;
        }
        if(data->state.exchange(state) == state)
            return;
        if(data->hwnd)
            PostMessageW(data->hwnd, WM_APP + 201, 0, 0);
    }

    void Tray::set_enabled(bool enabled) {
        TrayWinData *data = get_data(this);
        if(!data)
            return;

        const bool was_enabled = data->enabled.exchange(enabled);
        if(was_enabled == enabled)
            return;

        if(!enabled && data->hwnd)
            PostMessageW(data->hwnd, WM_APP + 202, 0, 0);
        else if(enabled && data->hwnd)
            PostMessageW(data->hwnd, WM_APP + 203, 0, 0);
        else if(enabled && !data->running.load()) {
            data->running.store(true);
            data->settled.store(false);
            data->worker = std::thread(tray_thread_main, this, data);
            for(int i = 0; i < 50 && !data->settled.load(); ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }

    void Tray::run_action(TrayAction action) {
        switch(action) {
            case TrayAction::TOGGLE_SHOW: if(on_toggle_show) on_toggle_show(); break;
            case TrayAction::TOGGLE_RECORD: if(on_toggle_record) on_toggle_record(); break;
            case TrayAction::TOGGLE_REPLAY: if(on_toggle_replay) on_toggle_replay(); break;
            case TrayAction::SAVE_REPLAY: if(on_save_replay) on_save_replay(); break;
            case TrayAction::QUIT: if(on_quit) on_quit(); break;
        }
    }

    const TrayPixmap* Tray::get_current_pixmap() const {
        return nullptr;
    }
}

#endif
