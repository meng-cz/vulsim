#pragma once

#include "bridge.hpp"
#include "vulir/emission_inputs.hpp"

namespace vulir::statics {
inline const std::map<TraceKind, string> traceKinds = {
    {TraceKind::Register,"register"},{TraceKind::Call,"call"},{TraceKind::Argument,"argument"},
    {TraceKind::Response,"response"},{TraceKind::Return,"return"},{TraceKind::Stage,"stage"}
};

Json captureTrace(const ObservationPlan &, const Nodes &);
ObservationPlan assembleTrace(const Json &, const Nodes &);
} // namespace vulir::statics
