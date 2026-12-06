#pragma once

#include "Button.hpp"

#include <memory>
#include <string>

namespace gsr {
    class PageStack;

    std::unique_ptr<Button> create_directory_button(PageStack *page_stack, const std::string &directory, std::string page_name);
}
