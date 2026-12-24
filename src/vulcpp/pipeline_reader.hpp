#pragma once

#include "cppparse.hpp"

namespace vulcpp {

// Normalize endpoint declarations independently of the pipeline attributes.
std::vector<cppparse::MacroEntry> readEndpoints(const cppparse::MacroEntry &normalized);

// Remove only the declaration prefix. Preserve positions in the residual body.
std::vector<cppparse::MacroEntry> readStates(cppparse::MacroEntry &stage);

} // namespace vulcpp
