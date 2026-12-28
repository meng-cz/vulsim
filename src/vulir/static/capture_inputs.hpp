#pragma once

#include "project.h"
#include "vulir/emission_inputs.hpp"

namespace vulir {

ObservationPlan resolveObservation(const VulStaticProject &, const EmitOptions &);

struct CapturedUnit : CompilationUnit {
    string component_dir;
};

vector<CapturedUnit> copyCompilationInputs(const VulStaticProject &, const std::filesystem::path &);

} // namespace vulir
