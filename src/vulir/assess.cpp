#include "assess.hpp"
#include "project.hpp"

namespace vulir {
ProjectStatus Project::assess(ProjectState requested, const BuildOptions &options) const {
    switch (requested) {
        case ProjectState::Editable:
            return {ProjectState::Editable, checkFormat(), document().entry};
        case ProjectState::Valid:
            return analyze(options);
        case ProjectState::Buildable:
            const auto generator = options.backendFor(document()) == VulComponentBackend::Simulation
                ? detail::assessSim : detail::assessRtl;
            if (generator) return (this->*generator)(options);
            return {ProjectState::Editable, failure(ErrorCode::IR_UNSUPPORTED,
                "Buildable requires the selected generation backend")};
    }
    return {ProjectState::Editable, failure(ErrorCode::IR_UNSUPPORTED, "Unknown project state")};
}

ProjectStatus Project::assess(ProjectState requested) const {
    return assess(requested, {});
}
} // namespace vulir
