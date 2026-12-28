#include "vulir/generation.hpp"

#include "vulir/frozen.hpp"

namespace vulir {
void emitSim(VulStaticProject &project, const std::filesystem::path &output, const EmitOptions &options) {
    const auto input = detail::prepareDirect(project, options, nullptr);
    statics::generateSim(input, output);
}

GeneratedFiles Project::simgen() const { return simgen({}); }

GeneratedFiles Project::simgen(const BuildOptions &options) const {
    return detail::generate(*this, options, VulComponentBackend::Simulation, statics::generateSim);
}

ProjectStatus emitSim(const FrozenBuild &build, ArtifactSink &sink) {
    return detail::reuse(build.state_->analysis, build.state_->options,
                         VulComponentBackend::Simulation, statics::generateSim, sink);
}
} // namespace vulir
