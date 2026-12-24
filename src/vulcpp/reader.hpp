#pragma once

#include "vulir/input.hpp"
#include <filesystem>

namespace vulcpp {
// Read one logical unit. The reference is valid until the next append.
vulir::Unit &readUnit(vulir::Design &, const std::string &name,
                      const std::filesystem::path &, vulir::FileRole,
                      bool simulation_model = false, size_t ordinal = 0);
} // namespace vulcpp
