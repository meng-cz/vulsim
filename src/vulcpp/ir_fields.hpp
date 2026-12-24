#pragma once

#include "cppparse.hpp"
#include "vulir/model.hpp"

namespace vulcpp {
void readFields(vulir::Node &, const cppparse::MacroEntry &normalized);
// Queue and child ports share the dotted source syntax. Resolve after reading
// the declaration list so that a connection may precede the local queue.
void resolveAsyncRefs(std::vector<vulir::Node> &decls);
} // namespace vulcpp
