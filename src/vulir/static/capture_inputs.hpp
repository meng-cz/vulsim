#pragma once

#include "project.h"
#include "inputs.hpp"
#include "vulir/emit_options.hpp"

namespace vulir {
namespace statics {
Json captureTrace(const ObservationPlan &, const Nodes &);
}

ObservationPlan resolveObservation(const VulStaticProject &, const EmitOptions &);

struct CapturedUnit : CompilationUnit {
    string component_dir;
};

vector<CapturedUnit> copyCompilationInputs(const VulStaticProject &, const std::filesystem::path &);

} // namespace vulir
