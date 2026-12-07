#ifndef MGLWIN_WIN32_UTILS_HPP
#define MGLWIN_WIN32_UTILS_HPP

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>

#include <string>
#include <string_view>

namespace mglwin {

inline std::wstring utf8_to_wide(std::string_view str) {
    if(str.empty())
        return std::wstring();

    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, str.data(), (int)str.size(), nullptr, 0);
    if(count <= 0) {
        // Fall back to replacing invalid sequences instead of failing.
        const int fallback_count = MultiByteToWideChar(CP_UTF8, 0, str.data(), (int)str.size(), nullptr, 0);
        if(fallback_count <= 0)
            return std::wstring();
        std::wstring result((size_t)fallback_count, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, str.data(), (int)str.size(), &result[0], fallback_count);
        return result;
    }

    std::wstring result((size_t)count, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, str.data(), (int)str.size(), &result[0], count);
    return result;
}

inline std::string wide_to_utf8(std::wstring_view str) {
    if(str.empty())
        return std::string();

    const int count = WideCharToMultiByte(CP_UTF8, 0, str.data(), (int)str.size(), nullptr, 0, nullptr, nullptr);
    if(count <= 0)
        return std::string();

    std::string result((size_t)count, '\0');
    WideCharToMultiByte(CP_UTF8, 0, str.data(), (int)str.size(), &result[0], count, nullptr, nullptr);
    return result;
}

inline std::string wide_to_utf8(const wchar_t *str, int len) {
    if(!str || len <= 0)
        return std::string();
    return wide_to_utf8(std::wstring_view(str, (size_t)len));
}

inline void sleep_seconds(double seconds) {
    if(seconds <= 0.0)
        return;
    const double milliseconds = seconds * 1000.0;
    if(milliseconds >= (double)INFINITE)
        Sleep(INFINITE);
    else
        Sleep((DWORD)(milliseconds + 0.5));
}

} // namespace mglwin

#endif // MGLWIN_WIN32_UTILS_HPP
