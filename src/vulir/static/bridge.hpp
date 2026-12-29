#pragma once

#include "concrete.hpp"
#include "emission_project.hpp"
#include "vulir/emission_inputs.hpp"

namespace vulir::statics {
ObservationPlan assembleTrace(const Json &, const Nodes &);
void assembleDefinitions(const StaticProject &, VulEmissionProject &, const Nodes &);
void assembleTree(const StaticProject &, VulEmissionProject &, const Nodes &);
void assembleInputs(const StaticProject &, const Blobs &, VulEmissionProject &, const Nodes &,
                    const std::filesystem::path &);
} // namespace vulir::statics
