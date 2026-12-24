#pragma once

#include "model.hpp"
#include <functional>

namespace vulir {
struct Location {
    string path, unit_id, node_id;
};
Location locate(const Document &, const string &id);
void visitElements(const Document &, const std::function<void(const Location &)> &);
} // namespace vulir
