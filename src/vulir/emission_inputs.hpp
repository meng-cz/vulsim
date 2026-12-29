#pragma once

#include "compilation_inputs.hpp"
#include "resource_utils.hpp"

namespace vulir {
// No source package, generator or staging path is needed by a restored project.
struct EmissionInputs {
    vector<CompilationUnit> units;
    vector<VulResource> files;
    ObservationPlan observation;
    bool driver_files = false;
};

inline const vector<CompilationUnit> &copyCompilationInputs(const VulEmissionProject &project,
                                                            const std::filesystem::path &output) {
    const auto &inputs = *project.emission_inputs;
    for (const auto &file : inputs.files) vulresource::write(file, output);
    return inputs.units;
}

} // namespace vulir
