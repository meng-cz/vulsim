#pragma once

#include "snapshot.hpp"

namespace vulir::detail {
using Emitter = void (*)(VulStaticProject &, const std::filesystem::path &, const BuildOptions &);
ProjectStatus deliver(Analysis &, const BuildOptions &, Emitter, ArtifactSink &, const Document & = {});
ProjectStatus reuse(const Analysis &, const BuildOptions &, VulComponentBackend, Emitter, ArtifactSink &);
GeneratedFiles generate(const Project &, BuildOptions, VulComponentBackend, Emitter);
} // namespace vulir::detail
