#pragma once

#include "operations.hpp"

namespace vulir::detail {
// Core supplies separate archive members for the two absent capabilities.
// A host linking a generator supplies its corresponding constant directly.
using AssessGenerator = GeneratedFiles (Project::*)(const BuildOptions &) const;
extern const AssessGenerator assessSim;
extern const AssessGenerator assessRtl;
} // namespace vulir::detail
