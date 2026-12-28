#include "emission.hpp"
#include "pipeline_config.hpp"

namespace vulir {
void statics::generateRtl(const Emission &input, const std::filesystem::path &output) {
    auto timing = loadPipelineConfig(*input.work / "config/pipeline-delays.json");
    timing.source = input.timingSource;
    emitRtl(input.project, output, input.options, timing);
}

ProjectStatus emitStaticRtl(const StaticSnapshot &snapshot, ArtifactSink &sink, const StaticHost &host) {
    return statics::replay(snapshot, sink, host, false, statics::generateRtl);
}
} // namespace vulir
