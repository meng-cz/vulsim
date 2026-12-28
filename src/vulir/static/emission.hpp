#pragma once

#include "emission_project.hpp"
#include "vulir/emission.hpp"
#include "vulir/static.hpp"

namespace vulir::statics {
// One per emission. Only the host's temporary files and the decoded model
// survive assembly, never a pointer to the producer or its package providers.
struct Emission {
    VulEmissionProject project;
    EmitOptions options;
    // Display only. The timing coefficients are read from the captured bytes.
    std::filesystem::path timingSource = "config/pipeline-delays.json";
    std::shared_ptr<const std::filesystem::path> work;
};
using Emitter = void (*)(const Emission &, const std::filesystem::path &);
Emission assemble(const StaticProject &, const Blobs &, const StaticHost &);
void generateSim(const Emission &, const std::filesystem::path &);
void generateRtl(const Emission &, const std::filesystem::path &);
ProjectStatus deliver(const ProjectStatus &, const Emission &, Emitter, ArtifactSink &, const Document & = {});
ProjectStatus replay(const StaticSnapshot &, ArtifactSink &, const StaticHost &, bool sim, Emitter);
} // namespace vulir::statics
