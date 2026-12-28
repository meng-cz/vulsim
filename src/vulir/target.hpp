#pragma once

#include <string>

namespace vulcomponent {
struct BuildTarget {
    std::string backend = "sim";
    std::string route = "native";
    std::string vendor = "generic";
    std::string family = "generic";
    bool release = false;
};
} // namespace vulcomponent
