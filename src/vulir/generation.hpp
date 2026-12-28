#pragma once

#include "snapshot.hpp"
#include "static/emission.hpp"

namespace vulir::statics {
void finishRtl(const Emission &, const std::filesystem::path &);
}

namespace vulir::detail {
statics::Emission prepare(const VulStaticProject &, const BuildOptions &, const vulcomponent::BuildTarget &);
statics::Emission prepareDirect(const VulStaticProject &, const EmitOptions &, const PipelineTimingConfig *hostTiming);
ProjectStatus reuse(const Analysis &, const BuildOptions &, VulComponentBackend, statics::Emitter, ArtifactSink &);
GeneratedFiles generate(const Project &, BuildOptions, VulComponentBackend, statics::Emitter);
} // namespace vulir::detail
