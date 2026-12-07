#ifdef _WIN32

#include "../../include/Clipboard/ClipboardWin.hpp"
#include "../../include/Win32Compat.hpp"
#include <shellapi.h>
#include <shlobj.h>

#include <cstring>
#include <string>
#include <vector>

namespace gsr {
    static std::wstring utf8_to_wide(const std::string &str) {
        if(str.empty())
            return std::wstring();
        const int size = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, nullptr, 0);
        if(size <= 0)
            return std::wstring();
        std::wstring result((size_t)size, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, result.data(), size);
        return result;
    }

    static bool set_clipboard_data(UINT format, const void *data, size_t size) {
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, size);
        if(!memory)
            return false;
        void *dest = GlobalLock(memory);
        if(!dest) {
            GlobalFree(memory);
            return false;
        }
        memcpy(dest, data, size);
        GlobalUnlock(memory);
        if(!SetClipboardData(format, memory)) {
            GlobalFree(memory);
            return false;
        }
        return true;
    }

    void ClipboardWin::set_current_file(const std::string &filepath, FileType) {
        if(!OpenClipboard(NULL))
            return;

        EmptyClipboard();

        if(!filepath.empty()) {
            const std::wstring wide_filepath = utf8_to_wide(filepath);
            DROPFILES drop_files{};
            drop_files.pFiles = sizeof(DROPFILES);
            drop_files.fWide = TRUE;

            const size_t path_bytes = (wide_filepath.size() + 2) * sizeof(wchar_t);
            std::vector<unsigned char> buffer(sizeof(DROPFILES) + path_bytes, 0);
            memcpy(buffer.data(), &drop_files, sizeof(DROPFILES));
            memcpy(buffer.data() + sizeof(DROPFILES), wide_filepath.c_str(), wide_filepath.size() * sizeof(wchar_t));
            // The double null terminator is already present because the
            // buffer was zero-initialized.
            set_clipboard_data(CF_HDROP, buffer.data(), buffer.size());

            const wchar_t *text = wide_filepath.c_str();
            set_clipboard_data(CF_UNICODETEXT, text, (wide_filepath.size() + 1) * sizeof(wchar_t));
        }

        CloseClipboard();
    }
}

#endif
