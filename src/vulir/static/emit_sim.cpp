#include "emission.hpp"

namespace vulir {
void statics::generateSim(const Emission &input, const std::filesystem::path &output) {
    emitSim(input.project, output, input.options);
}

ProjectStatus emitStaticSim(const StaticSnapshot &snapshot, ArtifactSink &sink, const StaticHost &host) {
    return statics::replay(snapshot, sink, host, true, statics::generateSim);
}
} // namespace vulir
