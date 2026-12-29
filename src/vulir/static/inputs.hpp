#pragma once

#include "concrete.hpp"
#include "vulir/compilation_inputs.hpp"

namespace vulir::statics {
inline const std::map<TraceKind, string> traceKinds = {
    {TraceKind::Register,"register"},{TraceKind::Call,"call"},{TraceKind::Argument,"argument"},
    {TraceKind::Response,"response"},{TraceKind::Return,"return"},{TraceKind::Stage,"stage"}
};
} // namespace vulir::statics
