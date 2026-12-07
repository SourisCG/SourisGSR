#pragma once

#ifdef _WIN32

#include "Clipboard.hpp"

namespace gsr {
    class ClipboardWin : public Clipboard {
    public:
        ClipboardWin() = default;
        ~ClipboardWin() override = default;
        ClipboardWin(const ClipboardWin&) = delete;
        ClipboardWin& operator=(const ClipboardWin&) = delete;

        void set_current_file(const std::string &filepath, FileType file_type) override;
    };
}

#endif
