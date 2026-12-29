#pragma once

#include "validation.hpp"
#include "module/instance.hpp"

namespace vulir::statics {
using Nodes = std::vector<std::shared_ptr<VulStaticModuleInstance>>;

namespace defs {
inline constexpr std::string_view roles[] = {"ordinary", "input", "output", "inputValid", "outputValid"};
inline constexpr std::string_view policies[] = {"fifo", "lru", "mru"};

using Instance = VulStaticModuleInstance;
using Dims = vector<ConfigRealValue>;
} // namespace defs
} // namespace vulir::statics
