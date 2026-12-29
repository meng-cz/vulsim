#pragma once

#include "breakpoint.hpp"

namespace vulir {

struct ObservationPlan {
    bool enabled = false;
    VulTraceTable table;
    vector<VulBreakPointSpec> breaks;
    uint64_t history = 0;
};

struct CompilationUnit {
    vector<string> sources, support, include_dirs;
};
} // namespace vulir
