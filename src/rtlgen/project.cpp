#include "vulir/generation.hpp"

#include "vulir/frozen.hpp"

namespace vulir {
void emitRtl(VulStaticProject &project, const std::filesystem::path &output, const EmitOptions &options,
             const PipelineTimingConfig &timing) {
    validateRtlDriver(project, options);
    const auto input = detail::prepareDirect(project, options, &timing);
    emitRtl(input.project, output, input.options, timing);
    statics::finishRtl(input, std::filesystem::canonical(output));
}

GeneratedFiles Project::rtlgen() const { return rtlgen({}); }

GeneratedFiles Project::rtlgen(const BuildOptions &options) const {
    return detail::generate(*this, options, VulComponentBackend::RTL, statics::generateRtl);
}

ProjectStatus emitRtl(const FrozenBuild &build, ArtifactSink &sink) {
    return detail::reuse(build.state_->analysis, build.state_->options,
                         VulComponentBackend::RTL, statics::generateRtl, sink);
}
} // namespace vulir
