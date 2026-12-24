#pragma once

#include "component/generator.hpp"
#include "vulir/input.hpp"

namespace vulcomponent {
// Public declaration tree before specialization. No implementation is loaded.
Json stubDeclarations(const Package &, vulir::UnitView);
}
