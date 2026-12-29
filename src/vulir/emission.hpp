#pragma once

#include "emit_options.hpp"

struct VulEmissionProject;
struct PipelineTimingConfig;

namespace vulir {
void emitSim(const VulEmissionProject &, const std::filesystem::path &, const EmitOptions &);
void emitRtl(const VulEmissionProject &, const std::filesystem::path &, const EmitOptions &, const PipelineTimingConfig &);
} // namespace vulir
