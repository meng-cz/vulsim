#include "vulir/generation.hpp"
#include "pipeline_config.hpp"

#include "vulir/frozen.hpp"

namespace vulir {
static void generateRtl(VulStaticProject &project, const std::filesystem::path &out, const BuildOptions &opts) {
    validateRtlDriver(project, opts);
    auto timing = loadPipelineConfig(opts.config_dir / "pipeline-delays.json");
    emitRtl(project, out, opts, timing);
}

GeneratedFiles Project::rtlgen() const { return rtlgen({}); }

GeneratedFiles Project::rtlgen(const BuildOptions &options) const {
    return detail::generate(*this, options, VulComponentBackend::RTL, generateRtl);
}

ProjectStatus emitRtl(const FrozenBuild &build, ArtifactSink &sink) {
    return detail::reuse(build.state_->analysis, build.state_->options,
                         VulComponentBackend::RTL, generateRtl, sink);
}
} // namespace vulir
