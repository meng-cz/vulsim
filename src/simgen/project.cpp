#include "vulir/generation.hpp"

#include "vulir/frozen.hpp"

namespace vulir {
static void generateSim(VulStaticProject &project, const std::filesystem::path &out, const BuildOptions &opts) {
    emitSim(project, out, opts);
}

GeneratedFiles Project::simgen() const { return simgen({}); }

GeneratedFiles Project::simgen(const BuildOptions &options) const {
    return detail::generate(*this, options, VulComponentBackend::Simulation, generateSim);
}

ProjectStatus emitSim(const FrozenBuild &build, ArtifactSink &sink) {
    return detail::reuse(build.state_->analysis, build.state_->options,
                         VulComponentBackend::Simulation, generateSim, sink);
}
} // namespace vulir
