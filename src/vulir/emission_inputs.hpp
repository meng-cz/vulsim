#pragma once

#include "breakpoint.hpp"
#include "emission_project.hpp"
#include "resource_utils.hpp"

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
