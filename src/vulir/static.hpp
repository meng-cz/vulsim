#pragma once

#include "artifacts.hpp"
#include "static/reader.hpp"

namespace vulir {
struct StaticHost {
    std::filesystem::path temporaryDirectory;
    std::ostream *events = nullptr;
};

// Each single-backend target needs only its own entry point. The combined
// target additionally provides automatic dispatch from the sealed route.
ProjectStatus emitStaticSim(const StaticSnapshot &, ArtifactSink &, const StaticHost &host = {});
ProjectStatus emitStaticRtl(const StaticSnapshot &, ArtifactSink &, const StaticHost &host = {});
ProjectStatus emitStatic(const StaticSnapshot &, ArtifactSink &, const StaticHost &host = {});

// Compatibility for combined hosts that formerly included only this header.
// Reader and standalone backend clients see no capture interface.
#ifdef VULIR_LINK_STATIC_CAPTURE
struct Revision;
struct BuildOptions;
StaticSnapshot freezeStatic(Revision, BuildOptions);
StaticSnapshot freezeStatic(Revision);
#endif
} // namespace vulir
