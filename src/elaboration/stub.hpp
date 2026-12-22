#pragma once

#include "component/generator.hpp"

namespace vulcomponent {
// Public declaration tree before specialization. No implementation is loaded.
Json stubDeclarations(const Package &, const std::filesystem::path &interface_file);
}
