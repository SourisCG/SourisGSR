#pragma once

#include <string>
#include <string_view>

namespace gsr {
    std::string sha256_hex(std::string_view data);
}
