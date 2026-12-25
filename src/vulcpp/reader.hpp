#pragma once

#include "vulir/input.hpp"
#include <filesystem>

namespace vulcpp {
struct ReloadMatch {
    std::map<std::string,std::string> matched;
    std::vector<std::string> invalidated, ambiguous;
};
ReloadMatch matchReload(const vulir::Design &before, const vulir::Design &after);

// Read one logical unit. The reference is valid until the next append.
vulir::Unit &readUnit(vulir::Design &, const std::string &name,
                      const std::filesystem::path &, vulir::FileRole,
                      bool simulation_model = false, size_t ordinal = 0);
} // namespace vulcpp
