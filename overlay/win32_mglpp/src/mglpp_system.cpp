#include <mglpp/system/Clock.hpp>
#include <mglpp/system/Utf8.hpp>
#include <mglpp/system/MemoryMappedFile.hpp>
#include <mglpp/window/Keyboard.hpp>
#include <mglpp/window/Clipboard.hpp>

extern "C" {
#include <mgl/system/clock.h>
#include <mgl/system/utf8.h>
#include <mgl/system/fileutils.h>
#include <mgl/window/key.h>
}

#include "win32_utils.hpp"

#include <windows.h>

#include <cstring>

namespace mgl {

    /* ---- Clock ------------------------------------------------------------ */
    Clock::Clock() {
        mgl_clock_init(&clock);
    }

    double Clock::restart() {
        return mgl_clock_restart(&clock);
    }

    double Clock::get_elapsed_time_seconds() {
        return mgl_clock_get_elapsed_time_seconds(&clock);
    }

    /* ---- Utf8 ------------------------------------------------------------- */
    bool utf8_get_codepoint_length(unsigned char b, size_t *codepoint_length) {
        return mgl_utf8_get_codepoint_length(b, codepoint_length);
    }

    bool utf8_decode(const unsigned char *str, size_t size, uint32_t *decoded_codepoint, size_t *codepoint_length) {
        return mgl_utf8_decode(str, size, decoded_codepoint, codepoint_length);
    }

    size_t utf8_get_start_of_codepoint(const unsigned char *str, size_t size, size_t offset) {
        return mgl_utf8_get_start_of_codepoint(str, size, offset);
    }

    size_t utf8_index_to_byte_index(const unsigned char *str, size_t size, size_t index) {
        return mgl_utf8_index_to_byte_index(str, size, index);
    }

    size_t byte_index_to_utf8_index(const unsigned char *str, size_t size, size_t index) {
        return mgl_byte_index_to_utf8_index(str, size, index);
    }

    size_t utf8_get_character_count(const unsigned char *str, size_t size) {
        return mgl_utf8_get_character_count(str, size);
    }

    size_t utf32_get_utf8_count(const uint32_t *str, size_t size) {
        return mgl_utf32_get_utf8_count(str, size);
    }

    std::u32string utf8_to_utf32(const unsigned char *utf8_str, size_t utf8_size) {
        std::u32string result;
        result.resize(utf8_size);
        if(utf8_size > 0)
            result.resize(mgl_utf8_to_utf32(utf8_str, utf8_size, (uint32_t*)&result[0], result.size()));
        return result;
    }

    std::u32string utf8_to_utf32(const std::string &str) {
        return utf8_to_utf32((const unsigned char*)str.data(), str.size());
    }

    std::string utf32_to_utf8(const uint32_t *utf32_str, size_t utf32_size) {
        std::string result;
        result.resize(utf32_size * 4);
        if(utf32_size > 0)
            result.resize(mgl_utf32_to_utf8(utf32_str, utf32_size, (unsigned char*)&result[0], result.size()));
        return result;
    }

    std::string utf32_to_utf8(const std::u32string &str) {
        return utf32_to_utf8((const uint32_t*)str.data(), str.size());
    }

    /* ---- MemoryMappedFile ------------------------------------------------- */
    MemoryMappedFile::MemoryMappedFile() {
        memory_mapped_file.data = nullptr;
        memory_mapped_file.size = 0;
        memory_mapped_file.fd = -1;
        memory_mapped_file.file_handle = nullptr;
        memory_mapped_file.mapping_handle = nullptr;
    }

    MemoryMappedFile::~MemoryMappedFile() {
        mgl_mapped_file_unload(&memory_mapped_file);
    }

    bool MemoryMappedFile::load(const char *filepath, LoadOptions load_options) {
        if(memory_mapped_file.data || memory_mapped_file.file_handle || memory_mapped_file.mapping_handle)
            mgl_mapped_file_unload(&memory_mapped_file);

        mgl_memory_mapped_file_load_options mapped_file_load_options = {
            load_options.readable,
            load_options.writable
        };
        return mgl_mapped_file_load(filepath, &memory_mapped_file, &mapped_file_load_options) == 0;
    }

    void* MemoryMappedFile::data() {
        return memory_mapped_file.data;
    }

    size_t MemoryMappedFile::size() {
        return memory_mapped_file.size;
    }

    const mgl_memory_mapped_file* MemoryMappedFile::internal_mapped_file() const {
        return &memory_mapped_file;
    }

    /* ---- Keyboard --------------------------------------------------------- */
    const char* Keyboard::key_to_string(Key key) {
        return mgl_key_to_string((mgl_key)key);
    }

    bool Keyboard::key_is_modifier(Key key) {
        return mgl_key_is_modifier((mgl_key)key);
    }

    uint64_t Keyboard::key_to_x11_keysym(Key key) {
        return mgl_key_to_x11_keysym((mgl_key)key);
    }

    /* ---- Clipboard -------------------------------------------------------- */
    static bool open_clipboard_retry(HWND owner) {
        for(int i = 0; i < 20; ++i) {
            if(OpenClipboard(owner))
                return true;
            Sleep(1);
        }
        return false;
    }

    void Clipboard::set_string(const std::string &str) {
        const std::wstring wide = mglwin::utf8_to_wide(str);
        const size_t bytes = (wide.size() + 1) * sizeof(wchar_t);

        if(!open_clipboard_retry(nullptr))
            return;

        if(EmptyClipboard()) {
            HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
            if(memory) {
                void *locked = GlobalLock(memory);
                if(locked) {
                    memcpy(locked, wide.c_str(), bytes);
                    GlobalUnlock(memory);
                    if(SetClipboardData(CF_UNICODETEXT, memory))
                        memory = nullptr;
                }
                if(memory)
                    GlobalFree(memory);
            }
        }
        CloseClipboard();
    }

    std::string Clipboard::get_string() {
        std::string result;
        if(!open_clipboard_retry(nullptr))
            return result;

        if(IsClipboardFormatAvailable(CF_UNICODETEXT)) {
            HANDLE handle = GetClipboardData(CF_UNICODETEXT);
            if(handle) {
                const wchar_t *locked = (const wchar_t*)GlobalLock(handle);
                if(locked) {
                    const size_t max_chars = GlobalSize(handle) / sizeof(wchar_t);
                    size_t length = 0;
                    while(length < max_chars && locked[length] != L'\0')
                        ++length;
                    result = mglwin::wide_to_utf8(locked, (int)length);
                    GlobalUnlock(handle);
                }
            }
        }

        CloseClipboard();
        return result;
    }
}
