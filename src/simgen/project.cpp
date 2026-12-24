#include "vulir/generation.hpp"

namespace vulir {
GeneratedFiles Project::simgen() const { return simgen({}); }

GeneratedFiles Project::simgen(const BuildOptions &options) const {
    return detail::generate(*this, options, VulComponentBackend::Simulation,
        [](VulStaticProject &project, const std::filesystem::path &out, const BuildOptions &opts) {
            emitSim(project, out, opts);
        });
}
} // namespace vulir
