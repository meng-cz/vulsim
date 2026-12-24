#include "vulir/generation.hpp"
#include "pipeline_config.hpp"

namespace vulir {
GeneratedFiles Project::rtlgen() const { return rtlgen({}); }

GeneratedFiles Project::rtlgen(const BuildOptions &options) const {
    return detail::generate(*this, options, VulComponentBackend::RTL,
        [](VulStaticProject &project, const std::filesystem::path &out, const BuildOptions &opts) {
            validateRtlDriver(project, opts);
            auto timing = loadPipelineConfig(opts.config_dir / "pipeline-delays.json");
            emitRtl(project, out, opts, timing);
        });
}
} // namespace vulir
